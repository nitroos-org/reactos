/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSIX deployment acceptance tests: measured Windows 10 22H2 rows of the PackageManager
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every check names its measurement row (P00b ... P27) and expects what Windows gave, per caller class:
 * "standard user" is a throw-away local account (the call runs in a second process of this program, logged
 * on with CreateProcessWithLogonW), "elevated" is the test process itself. Where the project decided to be
 * stricter than Windows the line says OUR RULE and names the decision. Rows that were not measured are
 * skipped with their id (VERIFY ON ORACLE).
 *
 * Packages, certificates and keys are built and removed at run time; nothing is stored in the tree and the
 * network is not used. A failing run cleans up in every path (AppxCleanup, also from atexit and an
 * unhandled exception).
 */

#include "appxlib.h"
#include <reactos/appxclient.h>

/* The result codes of the measured rows */
#define E_UNTRUSTED_ROOT      0x800B0109
#define E_NOT_SIGNED          0x800B0100
#define E_BAD_EKU             0x800B0110
#define E_POLICY_STD          0x80073D19
#define E_POLICY_ADM          0x80073CFF
#define E_ACCESSDENIED_       0x80070005
#define E_BLOCKMAP_HASH_ADM   0x80080207
#define E_ARCH_ADM            0x80073D10
#define E_DOWNGRADE_ADM       0x80073D06
#define E_SAMEID_ADM          0x80073CFB
#define E_MINVER              0x80080204
#define E_MISSING_DEP_ADM     0x80073CF3
#define E_CANCELED            0x80073CF8
#define E_CORRUPT_ZIP         0x80073CF0

static LONG g_hooked;

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    AppxCleanup();
    return EXCEPTION_CONTINUE_SEARCH;
}

static void at_exit(void) { AppxCleanup(); }

static BOOL setup(BOOL users, BOOL trusted)
{
    if (!g_hooked)
    {
        g_hooked = 1;
        atexit(at_exit);
        SetUnhandledExceptionFilter(crash_filter);
    }
    if (!AppxInit()) { ok(0, "AppxInit: no WinRT (combase) or no work directory\n"); return FALSE; }
    if (!AppxCreateCert(0)) { ok(0, "creating the test certificate failed: %lu\n", GetLastError()); return FALSE; }
    if (users && !AppxCreateUsers()) { ok(0, "creating the two standard users failed\n"); return FALSE; }
    if (trusted && !AppxTrust(0, L"Root")) { ok(0, "adding the test certificate to LocalMachine\\Root failed: %lu\n", GetLastError()); return FALSE; }
    return TRUE;
}

typedef struct { WCHAR path[MAX_PATH]; WCHAR full[200]; WCHAR fam[200]; } PKG;

static int g_tag;

static PKGSPEC base_spec(void)
{
    PKGSPEC s;
    memset(&s, 0, sizeof(s));
    s.sign = 1;
    s.ext = T1_EXT;
    s.tag = ++g_tag;
    return s;
}

static BOOL build(PKG *p, const PKGSPEC *s)
{
    BOOL r = AppxBuild(s, p->path, p->full, p->fam);
    ok(r, "building the package failed (signing: 0x%08lx)\n", (ULONG)AppxLastSignResult());
    return r;
}

static DEPLOY add(CALLER who, const PKG *p)
{
    DEPLOY d;
    AppxDeploy(who, OP_ADD, p->path, 0, 0, &d);
    return d;
}

static void purge(const PKG *p) { AppxPurge(p->full, p->fam); }

/* registration for the provisioning user follows the call by a moment */
static BOOL registered_soon(CALLER who, const WCHAR *fam)
{
    int i;
    for (i = 0; i < 30; i++)
    {
        if (AppxRegistered(who, fam)) return TRUE;
        Sleep(500);
    }
    return FALSE;
}

#define CALLER_NAME(w) ((w) == CALLER_ADMIN ? "elevated" : "standard user")

/* Install under one caller and compare the code; registered for that caller afterwards when it completed */
static void expect_add(const char *row, CALLER who, const PKG *p, HRESULT expected)
{
    DEPLOY d = add(who, p);
    EXPECT_CODE(row, who, d, expected);
    if (expected == S_OK && d.code == S_OK)
        ok(AppxRegistered(who, p->fam), "%s %s: completed but the package is not registered for the caller\n", row, CALLER_NAME(who));
}

/* ---------------------------------------------------------------------------------------------- trust and policy */

/* the command of HKCU\Software\Classes\<scheme>\shell\open\command (FALSE and an empty string when there is none) */
static BOOL proto_command(const WCHAR *scheme, WCHAR *cmd, DWORD units)
{
    WCHAR path[200];
    DWORD size = units * sizeof(WCHAR);
    HKEY key;
    BOOL ok_ = FALSE;

    cmd[0] = 0;
    swprintf(path, ARRAYSIZE(path), L"Software\\Classes\\%ls\\shell\\open\\command", scheme);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        ok_ = RegQueryValueExW(key, NULL, NULL, NULL, (BYTE *)cmd, &size) == ERROR_SUCCESS;
        RegCloseKey(key);
    }
    return ok_;
}

static void proto_set_command(const WCHAR *scheme, const WCHAR *cmd)
{
    WCHAR path[200];
    HKEY key;

    swprintf(path, ARRAYSIZE(path), L"Software\\Classes\\%ls\\shell\\open\\command", scheme);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)cmd, (lstrlenW(cmd) + 1) * sizeof(WCHAR));
        RegCloseKey(key);
    }
}

START_TEST(AppxTrust)
{
    PKG t1, unsigned1;
    PKGSPEC s;
    DEPLOY d;

    if (!setup(TRUE, FALSE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;
    s = base_spec(); s.sign = 0;
    build(&unsigned1, &s);

    /* P08b / S0: the certificate is in no store */
    expect_add("P08b", CALLER_STD, &t1, E_UNTRUSTED_ROOT);
    purge(&t1);
    expect_add("P08b", CALLER_ADMIN, &t1, E_UNTRUSTED_ROOT);
    purge(&t1);

    /* P00b, P00c: certificate in LocalMachine\Root */
    if (!AppxTrust(0, L"Root")) { ok(0, "adding to Root failed\n"); goto out; }
    expect_add("P00b", CALLER_STD, &t1, S_OK);
    purge(&t1);
    expect_add("P00c", CALLER_ADMIN, &t1, S_OK);
    purge(&t1);
    skip("P00c limited administrator (medium integrity token): not run from this test, measured: completes\n");

    skip("P00h Low-integrity caller of Add/Stage/Provision: not run from this test (no Low caller class), measured: refused at once with 0x80070005\n");

    /* P00g: only in LocalMachine\TrustedPeople, not in Root */
    AppxUntrust(0);
    if (AppxTrust(0, L"TrustedPeople"))
    {
        expect_add("P00g", CALLER_STD, &t1, S_OK);
        purge(&t1);
    }
    else ok(0, "adding to TrustedPeople failed\n");
    /* a signer that is expired is not trusted because it is in TrustedPeople: it is made while valid (APPX_EXPIRED_SIGNER_SECONDS), the package is added when it is not.
     * The code is VERIFY ON ORACLE (CERT_E_EXPIRED 0x800B0101 expected); that it is refused and not registered is the row */
    if (AppxCreateCert(2) && AppxTrust(2, L"TrustedPeople"))
    {
        PKG ex;

        s = base_spec(); s.sign = 3; s.publisher = AppxCertSubject(2);
        if (build(&ex, &s))
        {
            expect_add("P00g control (valid for the moment)", CALLER_ADMIN, &ex, S_OK);
            purge(&ex);
            Sleep((APPX_EXPIRED_SIGNER_SECONDS + 5) * 1000);
            d = add(CALLER_ADMIN, &ex);
            ok(FAILED(d.code) && !AppxRegistered(CALLER_ADMIN, ex.fam), "P00g expired signer in TrustedPeople: code 0x%08lx, registered %d\n", (ULONG)d.code, AppxRegistered(CALLER_ADMIN, ex.fam));
            purge(&ex);
        }
        AppxUntrust(2);
    }
    else ok(0, "creating or trusting the short-lived certificate failed\n");
    AppxUntrust(0);
    AppxTrust(0, L"Root");

    /* P00e1: Policies\Appx AllowAllTrustedApps = 0 */
    AppxPolicy(FALSE, L"AllowAllTrustedApps", 0);
    expect_add("P00e1", CALLER_STD, &t1, E_POLICY_STD);
    purge(&t1);
    expect_add("P00e1", CALLER_ADMIN, &t1, E_POLICY_ADM);
    purge(&t1);
    AppxPolicyReset();

    /* P00e2: AppModelUnlock AllowAllTrustedApps = 0 only: no effect */
    AppxPolicy(TRUE, L"AllowAllTrustedApps", 0);
    expect_add("P00e2", CALLER_STD, &t1, S_OK);
    purge(&t1);
    expect_add("P00e2", CALLER_ADMIN, &t1, S_OK);
    purge(&t1);
    AppxPolicyReset();

    /* P00e3: Policies = 1 and AppModelUnlock = 0: complete */
    AppxPolicy(FALSE, L"AllowAllTrustedApps", 1);
    AppxPolicy(TRUE, L"AllowAllTrustedApps", 0);
    expect_add("P00e3", CALLER_STD, &t1, S_OK);
    purge(&t1);
    expect_add("P00e3", CALLER_ADMIN, &t1, S_OK);
    purge(&t1);
    AppxPolicyReset();

    /* P00e4: Policies = 0 and AppModelUnlock = 1: refused */
    AppxPolicy(FALSE, L"AllowAllTrustedApps", 0);
    AppxPolicy(TRUE, L"AllowAllTrustedApps", 1);
    expect_add("P00e4", CALLER_STD, &t1, E_POLICY_STD);
    purge(&t1);
    expect_add("P00e4", CALLER_ADMIN, &t1, E_POLICY_ADM);
    purge(&t1);
    AppxPolicyReset();

    /* P00f: BlockNonAdminUserInstall = 1 */
    AppxPolicy(FALSE, L"BlockNonAdminUserInstall", 1);
    expect_add("P00f", CALLER_STD, &t1, E_ACCESSDENIED_);
    purge(&t1);
    expect_add("P00f", CALLER_ADMIN, &t1, S_OK);
    purge(&t1);
    AppxPolicyReset();

    /* P00d: certificate only in the current user's Root store: needs a confirmation dialog */
    skip("P00d (certificate only in CurrentUser\\Root): measured (M36-41, round 36) 0x800B0109 for a standard user and for a non-elevated administrator, "
         "the same code as with no trust at all; a root only in a user's own store is not honoured. Not run here: adding to the user Root store raises a "
         "confirmation dialog that a test cannot answer\n");

    /* P00h: unsigned package with AllowDevelopmentWithoutDevLicense = 1 and no trust: still not signed */
    AppxPolicy(TRUE, L"AllowDevelopmentWithoutDevLicense", 1);
    expect_add("P00h", CALLER_ADMIN, &unsigned1, E_NOT_SIGNED);
    purge(&unsigned1);
    expect_add("P00h", CALLER_STD, &unsigned1, E_NOT_SIGNED);
    purge(&unsigned1);
    AppxPolicyReset();
    (void)d;
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- package rules */

static void std_adm(const char *row, const PKG *p, HRESULT std, HRESULT adm)
{
    expect_add(row, CALLER_STD, p, std);
    purge(p);
    if (adm == (HRESULT)-1) { skip("%s elevated: not measured, VERIFY ON ORACLE\n", row); return; }
    expect_add(row, CALLER_ADMIN, p, adm);
    purge(p);
}

static void long_name(char *zip, char *bm, int total)
{
    int n = total - 4, k = 0, j;
    while (n > 0)
    {
        int seg = n > 200 ? 200 : n;
        for (j = 0; j < seg; j++) zip[k++] = 'd';
        n -= seg;
        if (n > 0) { zip[k++] = '/'; n--; }
    }
    strcpy(zip + k, ".txt");
    strcpy(bm, zip);
    for (k = 0; bm[k]; k++) if (bm[k] == '/') bm[k] = '\\';
}

/* TRUE when the package file carries a catalog of its own (an entry with that name) */
static BOOL package_has_catalog(const WCHAR *path)
{
    static const char name[] = "AppxMetadata/CodeIntegrity.cat";
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size, got = 0, i;
    BYTE *buf;
    BOOL found = FALSE;

    if (f == INVALID_HANDLE_VALUE) return FALSE;
    size = GetFileSize(f, NULL);
    buf = size != INVALID_FILE_SIZE ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
    if (buf && ReadFile(f, buf, size, &got, NULL))
        /* a local file header (PK\3\4, name length at 26, name at 30) whose name is the catalog's: the bytes of the program inside the
         * package carry the name as text too */
        for (i = 0; i + 30 + sizeof(name) - 1 <= got && !found; i++)
            found = buf[i] == 'P' && buf[i + 1] == 'K' && buf[i + 2] == 3 && buf[i + 3] == 4 &&
                    *(WORD *)(buf + i + 26) == sizeof(name) - 1 && !memcmp(buf + i + 30, name, sizeof(name) - 1);
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    CloseHandle(f);
    return found;
}

START_TEST(AppxPackageRules)
{
    PKG p, p2;
    PKGSPEC s;
    DEPLOY d;
    int i;
    char zip[600], bm[600];

    if (!setup(TRUE, TRUE)) goto out;

    /* P08 plain control and P02: the folder after an install */
    s = base_spec();
    if (!build(&p, &s)) goto out;
    d = add(CALLER_STD, &p);
    EXPECT_CODE("P08 control", CALLER_STD, d, S_OK);
    if (d.code == S_OK)
    {
        static const WCHAR *names[] = {L"app.exe", L"AppxBlockMap.xml", L"AppxManifest.xml", L"AppxMetadata\\CodeIntegrity.cat",
                                       L"AppxSignature.p7x", L"data\\a.txt", L"logo.png", L"microsoft.system.package.metadata"};
        WCHAR dir[MAX_PATH], f[MAX_PATH];
        AppxFolderPath(p.full, dir);
        for (i = 0; i < 8; i++)
        {
            _snwprintf(f, MAX_PATH, L"%ls\\%ls", dir, names[i]);
            /* Windows 10 19045 (R33 P02): the catalog is in the folder. The signer of the test builder (the system's mssign32) puts no
             * CodeIntegrity.cat into the package, so until it does the row is a known failure for that one file; it turns strict by itself */
            todo_if(i == 3 && !package_has_catalog(p.path))
            ok(GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES, "P02: %ls is missing from the package folder\n", names[i]);
        }
        _snwprintf(f, MAX_PATH, L"%ls\\[Content_Types].xml", dir);
        ok(GetFileAttributesW(f) == INVALID_FILE_ATTRIBUTES, "P02: [Content_Types].xml must not be in the package folder\n");
    }
    purge(&p);

    /* P08a: unsigned */
    s = base_spec(); s.sign = 0;
    if (build(&p, &s)) std_adm("P08a", &p, E_NOT_SIGNED, E_NOT_SIGNED);

    /* P08c: signed, then one payload byte changed (the zip CRC of that entry is stale). The R33 row (std 0x80073D19, elevated
     * 0x80080207) came from a hand-edited file; the same change made on a package of this writer measured 0x80073CF0
     * (ExtendedErrorCode 0x8007000D, invalid data) for both callers on Windows 10, so that is asserted. The wrong block hash
     * with a consistent CRC is row P08d. */
    s = base_spec(); s.tamper = 1;
    if (build(&p, &s)) std_adm("P08c", &p, E_CORRUPT_ZIP, E_CORRUPT_ZIP);

    /* P08d: signed over a block map with a wrong hash */
    s = base_spec(); s.corruptBlock = 1;
    if (build(&p, &s)) std_adm("P08d", &p, E_POLICY_STD, E_BLOCKMAP_HASH_ADM);

    /* P08e: ProcessorArchitecture arm64 */
    s = base_spec(); s.arch = "arm64";
    if (build(&p, &s)) std_adm("P08e", &p, E_POLICY_STD, E_ARCH_ADM);

    /* P08f: version 1.0.1.0 first, then 0.9.0.0 */
    s = base_spec(); s.version = "1.0.1.0";
    if (build(&p, &s))
    {
        s = base_spec(); s.version = "0.9.0.0";
        if (build(&p2, &s))
        {
            expect_add("P08f v2", CALLER_STD, &p, S_OK);
            expect_add("P08f v0", CALLER_STD, &p2, E_POLICY_STD);
            purge(&p); purge(&p2);
            expect_add("P08f v2", CALLER_ADMIN, &p, S_OK);
            expect_add("P08f v0", CALLER_ADMIN, &p2, E_DOWNGRADE_ADM);
            purge(&p); purge(&p2);
        }
    }

    /* P08g: the same full name with another payload */
    s = base_spec();
    if (build(&p, &s))
    {
        s = base_spec(); s.payload = "y";
        if (build(&p2, &s))
        {
            expect_add("P08g first", CALLER_STD, &p, S_OK);
            expect_add("P08g b", CALLER_STD, &p2, E_POLICY_STD);
            purge(&p); purge(&p2);
            expect_add("P08g first", CALLER_ADMIN, &p, S_OK);
            expect_add("P08g b", CALLER_ADMIN, &p2, E_SAMEID_ADM);
            purge(&p); purge(&p2);
        }
    }

    /* P08h: manifest publisher differs from the signer: the signer refuses to sign, no package exists */
    skip("P08h (manifest publisher differs from the signer): SignerSignEx2 refuses (0x8007000B), so this writer cannot build it signed. Measured "
         "with a hand-built signature (M36-44 V1, round 36): 0x80073CF0 for both callers (inner reason 0x8007000B). Needs a hand-signing mode of the writer\n");

    /* P08i: MinVersion 10.0.99999.0 */
    s = base_spec(); s.deps = "<TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.99999.0\" MaxVersionTested=\"10.0.99999.0\"/>";
    if (build(&p, &s)) std_adm("P08i", &p, E_MINVER, E_MINVER);

    /* P08j: a dependency on a missing framework */
    s = base_spec();
    s.deps = "<TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"/>"
             "<PackageDependency Name=\"Orm5.NoSuchFramework\" MinVersion=\"1.0.0.0\" Publisher=\"CN=Orm5Probe\"/>";
    if (build(&p, &s)) std_adm("P08j", &p, E_POLICY_STD, E_MISSING_DEP_ADM);

    /* P08k-t: the signer refuses these names/layouts/dates, only unsigned files exist */
    skip("P08k..P08s (extra zip entry, block map entry missing, case/umlaut pairs, ..\\ names, separators, device names, trailing dot/space, colon, extension not in [Content_Types].xml): "
         "SignerSignEx2 refuses (0x800B0003), so this writer cannot build them signed. Measured with a hand-built signature (M36-44, round 36), the SAME code for standard user "
         "and elevated: 0x80080205 (package open failed) for P08k extra zip entry, P08l block-map file missing from the zip, P08m2 two non-ASCII names equal beyond ASCII case, "
         "P08n1 '../x.txt', P08n2 'a/../../x.txt', P08o1 literal backslash, P08o2 %5C, P08o3 %2F, P08p1-3 CON.txt / nul / com1.dat, P08q1 'a.txt.', P08q2 'b.txt ', "
         "P08r 'a.txt:s' (%3A), P08s extension not in [Content_Types].xml; 0x80073CF0 (corrupt package) for P08m1 'Data/A.txt' + 'data/a.txt' (inner 0x8007000D). "
         "After each refusal no package, no folder and no loose file remained. Controls that complete: a name with U+007F, zip 'Data/A.txt' with block map 'Data\\a.txt', "
         "one non-ASCII name. Needs a hand-signing mode of the writer\n");
    skip("P08t (expired certificate, no time stamp): the signer refuses to build it. Measured with a hand-built signature (M36-44, round 36): 0x800B0101 for standard user "
         "and elevated\n");
    skip("P08x (certificate with a CRL distribution point nobody answers, M36-44 V15): measured COMPLETES for both callers (2.4 s and 0.5 s), registered, removed cleanly: "
         "no revocation hard failure\n");

    /* P08u: certificate without the code-signing EKU, valid, in Root */
    if (AppxCreateCert(1) && AppxTrust(1, L"Root"))
    {
        s = base_spec(); s.sign = 2; s.publisher = AppxCertSubject(1);
        if (build(&p, &s))
        {
            expect_add("P08u", CALLER_STD, &p, E_BAD_EKU);
            purge(&p);
            skip("P08u elevated: not measured, VERIFY ON ORACLE\n");
        }
        AppxUntrust(1);
    }
    else ok(0, "creating or trusting the certificate without the code-signing EKU failed\n");

    /* P08v: UWP style EntryPoint completes (standard user); packagedClassicApp without EntryPoint is refused */
    s = base_spec(); s.entry = "Orm5.App"; s.ext = NULL; s.name = "Orm5.UwpStyle";
    if (build(&p, &s)) { expect_add("P08v EntryPoint Orm5.App", CALLER_STD, &p, S_OK); purge(&p); }
    skip("P08v EntryPoint Orm5.App elevated: not measured, VERIFY ON ORACLE\n");
    s = base_spec(); s.entry = (const char *)1; s.ext = NULL; s.name = "Orm5.Classic";
    s.appAttr = " uap10:RuntimeBehavior=\"packagedClassicApp\" uap10:TrustLevel=\"mediumIL\"";
    if (build(&p, &s)) std_adm("P08v packagedClassicApp", &p, E_MINVER, E_MINVER);

    /* P08w: reserved looking protocol names complete (standard user).
     * OWNER DECISION PENDING (M36-43, round 36). Windows: the install of a package declaring http, ms-settings, shell, search-ms or ldap completes for a standard
     * user and for an elevated administrator, the state repository gets a protocol row for the name, HKCU\Software\Classes\<scheme> (value "URL Protocol") is created
     * for the registered user, UserChoice is not touched, and that class key is STILL THERE after the package is removed for all users. Ours (coordinator decision MSIX-6 D2):
     * the package is taken but a reserved scheme is NOT registered (the skip is logged), and removal deletes the class keys that it created, so no HKCU key is left.
     * The row below keeps the Windows value for the install; the registration and leftover-key behaviour is not asserted until the owner decides. */
    {
        static const char *protos[] = {"http", "ms-settings", "shell"};
        static const char *names[] = {"Orm5.ProtoA", "Orm5.ProtoB", "Orm5.ProtoC"};
        char ext[300];
        for (i = 0; i < 3; i++)
        {
            sprintf(ext, "<uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"%s\"/></uap:Extension>", protos[i]);
            s = base_spec(); s.ext = ext; s.name = names[i];
            if (build(&p, &s))
            {
                char row[32];
                sprintf(row, "P08w %s", protos[i]);
                expect_add(row, CALLER_STD, &p, S_OK);
                purge(&p);
            }
        }
    }
    skip("P08w elevated: not measured, VERIFY ON ORACLE\n");

    /* P22: long relative payload paths complete */
    {
        static const int lens[] = {259, 260, 400};
        for (i = 0; i < 3; i++)
        {
            char row[32];
            long_name(zip, bm, lens[i]);
            s = base_spec(); s.extraName = zip; s.extraBlock = bm;
            if (build(&p, &s))
            {
                sprintf(row, "P22 length %d", lens[i]);
                expect_add(row, CALLER_STD, &p, S_OK);
                purge(&p);
            }
        }
        memset(zip, 'd', 251); strcpy(zip + 251, ".txt"); strcpy(bm, zip);
        s = base_spec(); s.extraName = zip; s.extraBlock = bm;
        if (build(&p, &s)) { expect_add("P22 255 character segment", CALLER_STD, &p, S_OK); purge(&p); }
    }

#ifndef _WIN64
    /* a 32-bit system refuses an x64 package: ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE (VERIFY ON ORACLE: measured on a 32-bit Windows).
     * A 32-bit program on a 64-bit system is not on a 32-bit system. */
    {
        SYSTEM_INFO native;
        GetNativeSystemInfo(&native);
        if (native.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_AMD64)
        {
            s = base_spec(); s.arch = "x64";
            if (build(&p, &s)) { expect_add("P25 x64 on a 32-bit system", CALLER_ADMIN, &p, HRESULT_FROM_WIN32(15632)); purge(&p); }
        }
    }
#endif
    /* P25: x86 on x64 and neutral complete */
    s = base_spec(); s.arch = "x86";
    if (build(&p, &s)) { expect_add("P25 x86", CALLER_STD, &p, S_OK); purge(&p); }
    s = base_spec(); s.arch = "neutral";
    if (build(&p, &s)) { expect_add("P25 neutral", CALLER_STD, &p, S_OK); purge(&p); }

    /* Twice the same file completes both times (measured, no row id) */
    s = base_spec();
    if (build(&p, &s))
    {
        expect_add("P08 same file twice (1)", CALLER_STD, &p, S_OK);
        expect_add("P08 same file twice (2)", CALLER_STD, &p, S_OK);
        purge(&p);
    }
    /* review msix-9 M1: the registration names the machine's package root, whatever the caller's %ProgramFiles% says (a 32-bit caller has
     * "Program Files (x86)" there, any caller can change it) */
    s = base_spec();
    if (build(&p, &s))
    {
        WCHAR old_pf[MAX_PATH], want[MAX_PATH], cmd[2 * MAX_PATH];
        DWORD got = GetEnvironmentVariableW(L"ProgramFiles", old_pf, MAX_PATH), size = sizeof(cmd);
        HKEY key;

        SetEnvironmentVariableW(L"ProgramFiles", L"C:\\Orm5Bogus");
        expect_add("M1 protocol root", CALLER_ADMIN, &p, S_OK);
        if (got && got < MAX_PATH) SetEnvironmentVariableW(L"ProgramFiles", old_pf);
        AppxFolderPath(p.full, want);
        cmd[0] = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell\\open\\command", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
        {
            RegQueryValueExW(key, NULL, NULL, NULL, (BYTE *)cmd, &size);
            RegCloseKey(key);
        }
        ok(cmd[0] && wcsstr(cmd, want) && !wcsstr(cmd, L"Orm5Bogus"), "M1: the protocol command names %ls, not the machine's root: %ls\n", want, cmd);
        purge(&p);
    }

    /* The protocol key the service wrote goes with the package even when the package's own application has rewritten the command line
     * (a program of the package, with switches of its own: the Claude application does this); a key whose command starts a program
     * outside the package is another program's and stays. Own packages only. */
    s = base_spec();
    if (build(&p, &s))
    {
        WCHAR want[MAX_PATH], cmd[2 * MAX_PATH];
        HKEY key;

        expect_add("B1 protocol add", CALLER_ADMIN, &p, S_OK);
        AppxFolderPath(p.full, want);
        ok(proto_command(L"orm5probe", cmd, ARRAYSIZE(cmd)) && wcsstr(cmd, want), "B1: the service did not write the protocol key: %ls\n", cmd);
        {
            WCHAR rewritten[2 * MAX_PATH], *q = wcsstr(cmd, L"\" \"%1\"");

            if (q) { *q = 0; swprintf(rewritten, ARRAYSIZE(rewritten), L"%ls\" -- \"%%1\"", cmd); proto_set_command(L"orm5probe", rewritten); }
        }
        ok(proto_command(L"orm5probe", cmd, ARRAYSIZE(cmd)) && wcsstr(cmd, L" -- "), "B1: the test could not rewrite the command: %ls\n", cmd);
        AppxDeploy(CALLER_ADMIN, OP_REMOVE, p.full, 0, 0, &d);
        EXPECT_CODE("B1 remove", CALLER_ADMIN, d, S_OK);
        ok(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS,
           "B1: the protocol key of the removed package is still there\n");
        purge(&p);
    }
    /* B3: a program of the SAME NAME as the package outside the package root is not the package's (the match is the package's own image
     * directory, not any path component), B4: a quoted command with no closing quote is not read as the package's */
    {
        static const WCHAR *cmds[2] = { L"\"C:\\Orm5Elsewhere\\%FULL%\\app\\app.exe\" -- \"%1\"", L"\"%ROOT%\\%FULL%\\app\\app.exe -- %1" };
        static const char *rows_[2] = { "B3 same name outside the root", "B4 quote not closed" };
        int k;

        for (k = 0; k < 2; k++)
        {
            s = base_spec();
            if (!build(&p, &s)) continue;
            {
                WCHAR cmd[2 * MAX_PATH], root[MAX_PATH], *at;
                HKEY key;

                expect_add(rows_[k], CALLER_ADMIN, &p, S_OK);
                AppxFolderPath(p.full, root);
                at = wcsrchr(root, L'\\');
                if (at) *at = 0;                       /* the package root, without the full name */
                lstrcpyW(cmd, cmds[k]);
                {
                    WCHAR out[2 * MAX_PATH], *w = out;
                    const WCHAR *r;

                    for (r = cmds[k]; *r && w < out + ARRAYSIZE(out) - MAX_PATH; )
                    {
                        if (!wcsncmp(r, L"%FULL%", 6)) { lstrcpyW(w, p.full); w += lstrlenW(w); r += 6; }
                        else if (!wcsncmp(r, L"%ROOT%", 6)) { lstrcpyW(w, root); w += lstrlenW(w); r += 6; }
                        else *w++ = *r++;
                    }
                    *w = 0;
                    proto_set_command(L"orm5probe", out);
                }
                AppxDeploy(CALLER_ADMIN, OP_REMOVE, p.full, 0, 0, &d);
                EXPECT_CODE(rows_[k], CALLER_ADMIN, d, S_OK);
                ok(proto_command(L"orm5probe", cmd, ARRAYSIZE(cmd)) && wcsstr(cmd, L"app.exe"), "%s: the key was removed with the package\n", rows_[k]);
                if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe", 0, KEY_ALL_ACCESS, &key) == ERROR_SUCCESS)
                {
                    RegCloseKey(key);
                    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell\\open\\command");
                    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell\\open");
                    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell");
                    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe");
                }
                purge(&p);
            }
        }
    }
    s = base_spec();
    if (build(&p, &s))
    {
        WCHAR cmd[2 * MAX_PATH];
        HKEY key;

        expect_add("B2 protocol add", CALLER_ADMIN, &p, S_OK);
        proto_set_command(L"orm5probe", L"\"C:\\Windows\\System32\\notepad.exe\" \"%1\"");
        AppxDeploy(CALLER_ADMIN, OP_REMOVE, p.full, 0, 0, &d);
        EXPECT_CODE("B2 remove", CALLER_ADMIN, d, S_OK);
        ok(proto_command(L"orm5probe", cmd, ARRAYSIZE(cmd)) && wcsstr(cmd, L"notepad.exe"),
           "B2: another program's handler was deleted with the package: %ls\n", cmd);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe", 0, KEY_ALL_ACCESS, &key) == ERROR_SUCCESS)
        {
            RegCloseKey(key);
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell\\open\\command");
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell\\open");
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe\\shell");
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe");
        }
        purge(&p);
    }
    (void)d;
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- provisioning and the stricter rules */

static BOOL contains_i(const WCHAR *hay, const WCHAR *needle)
{
    size_t n = lstrlenW(needle), h = lstrlenW(hay), i;
    for (i = 0; i + n <= h; i++)
        if (CompareStringOrdinal(hay + i, (int)n, needle, (int)n, TRUE) == CSTR_EQUAL) return TRUE;
    return FALSE;
}

/* M36-42: the service a package declares, read from the service control manager */
static BOOL service_exists(const WCHAR *name)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), v;
    BOOL r = FALSE;
    if (!m) return FALSE;
    v = OpenServiceW(m, name, SERVICE_QUERY_CONFIG);
    if (v) { r = TRUE; CloseServiceHandle(v); }
    CloseServiceHandle(m);
    return r;
}

static void check_service(const WCHAR *name, DWORD start, const WCHAR *account, const WCHAR *full)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), v;
    BYTE buf[8192];
    DWORD need;
    QUERY_SERVICE_CONFIGW *q = (QUERY_SERVICE_CONFIGW *)buf;
    ok(m != NULL, "OpenSCManager failed: %lu\n", GetLastError());
    if (!m) return;
    v = OpenServiceW(m, name, SERVICE_QUERY_CONFIG);
    ok(v != NULL, "M36-42: the service %ls does not exist after the elevated install (%lu)\n", name, GetLastError());
    if (v)
    {
        if (QueryServiceConfigW(v, q, sizeof(buf), &need))
        {
            ok(q->dwStartType == start, "M36-42: start type %lu, expected %lu\n", q->dwStartType, start);
            ok(account ? (q->lpServiceStartName && !lstrcmpiW(q->lpServiceStartName, account)) : (!q->lpServiceStartName || !lstrcmpiW(q->lpServiceStartName, L"LocalSystem")),
               "M36-42: service account %ls\n", q->lpServiceStartName ? q->lpServiceStartName : L"(null)");
            ok(q->lpBinaryPathName && contains_i(q->lpBinaryPathName, full), "M36-42: image path %ls does not name the package folder\n",
               q->lpBinaryPathName ? q->lpBinaryPathName : L"(null)");
        }
        else ok(0, "QueryServiceConfig failed: %lu\n", GetLastError());
        CloseServiceHandle(v);
    }
    CloseServiceHandle(m);
}

START_TEST(AppxProvision)
{
    PKG t1, svc, fw;
    PKGSPEC s;
    DEPLOY d;

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;

    /* P12: standard user */
    AppxDeploy(CALLER_STD, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("P12 stage", CALLER_STD, d, S_OK);
    AppxDeploy(CALLER_STD, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("P12 provision", CALLER_STD, d, E_ACCESSDENIED_);
    AppxDeploy(CALLER_STD, OP_DEPROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("P12 deprovision", CALLER_STD, d, E_POLICY_STD);
    purge(&t1);

    /* P12: removal of the package of ANOTHER user.
     * Windows completes the call (the other user's registration then shows "pending removal").
     * OUR RULE (decision: stay stricter than Windows, a standard user cannot remove another user's package): refused,
     * the other user's registration is untouched. */
    expect_add("P12 setup (second user installs)", CALLER_STD2, &t1, S_OK);
    AppxDeploy(CALLER_STD, OP_REMOVE, t1.full, 0, 0, &d);
    ok(FAILED(d.code), "P12 OUR RULE: removing another user's package must be refused, code 0x%08lx\n", (ULONG)d.code);
    ok(AppxRegistered(CALLER_STD2, t1.fam), "P12 OUR RULE: the other user's registration must stay\n");
    AppxDeploy(CALLER_STD, OP_REMOVE_ALL, t1.full, 0x80000, 0, &d);
    EXPECT_CODE("P12 remove for all users", CALLER_STD, d, E_POLICY_STD);
    purge(&t1);

    /* P27: elevated RemoveForAllUsers while two users have it registered and neither is logged on interactively */
    expect_add("P27 setup", CALLER_STD, &t1, S_OK);
    expect_add("P27 setup", CALLER_STD2, &t1, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, t1.full, 0x80000, 0, &d);
    EXPECT_CODE("P27", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_STD2, t1.fam), "P27: the package is still registered for the second user\n");
    ok(!AppxRegistered(CALLER_STD, t1.fam), "P27: the package is still registered for the first user\n");
    ok(!AppxFolderExists(t1.full), "P27: the package folder is still there\n");
    purge(&t1);

    /* the per-logon function (the child userinit starts), run as the user */
    expect_add("L1 setup", CALLER_STD2, &t1, S_OK);
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("L1 a user who has it registered: the logon function leaves it", CALLER_STD2, d, S_OK);
    ok(d.found && AppxRegistered(CALLER_STD2, t1.fam), "L1: the registration is gone after the logon function\n");
    AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, t1.full, 0x80000, 0, &d);
    EXPECT_CODE("L2 removal for all users", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("L2 the other user's logon after the removal for all users", CALLER_STD2, d, S_OK);
    ok(!d.found && !AppxRegistered(CALLER_STD2, t1.fam), "L2: the other user still has the package or its protocol after their own logon function\n");
    purge(&t1);

    /* a user who is new after Provision: the logon function gives them the provisioned package */
    AppxDeploy(CALLER_ADMIN, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("L3 stage", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("L3 provision", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_STD2, t1.fam), "L3: the second user has the package before their logon\n");
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("L3 the new user's logon function", CALLER_STD2, d, S_OK);
    ok(d.found && AppxRegistered(CALLER_STD2, t1.fam), "L3: the new user did not get the provisioned package (protocol %d)\n", d.found);
    AppxDeploy(CALLER_ADMIN, OP_DEPROVISION, t1.fam, 0, 0, &d);
    purge(&t1);

    /* P11: stage and provision as the elevated user complete, the elevated user is registered at once, deprovision
     * completes and the registration stays */
    AppxDeploy(CALLER_ADMIN, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("P11 stage", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("P11 provision", CALLER_ADMIN, d, S_OK);
    ok(registered_soon(CALLER_ADMIN, t1.fam), "P11: the provisioning user is not registered (waited 15 s)\n");
    AppxDeploy(CALLER_ADMIN, OP_DEPROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("P11 deprovision", CALLER_ADMIN, d, S_OK);
    ok(AppxRegistered(CALLER_ADMIN, t1.fam), "P11: the deprovision removed the existing registration\n");
    purge(&t1);
    skip("P11 registration of another user at an interactive logon, and the user-store root: not measured (needs an interactive logon), VERIFY ON ORACLE\n");

    /* Packages that declare a service or firewall rules (M36-42, round 36: synthetic packages with their own names, the service under the Application's Extensions,
     * the firewall extension under the Package's Extensions; a service at Package level is refused 0x80080204).
     * S1 service localSystem + packagedServices + localSystemServices: standard user 0x80073D19, elevated completes (service created, start type manual, account LocalSystem,
     * image under WindowsApps), removal removes the service. S3 service localService +
     * packagedServices: standard user 0x80073D19, elevated completes (account LocalService). Our refusal of a non-elevated caller equals the Windows value here. */
    s = base_spec(); s.name = "Orm5.Svc";
    s.ext = "<desktop6:Extension Category=\"windows.service\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
            "<desktop6:Service Name=\"Orm5ApitestSvc\" StartupType=\"manual\" StartAccount=\"localSystem\"/></desktop6:Extension>";
    s.caps = "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/><rescap:Capability Name=\"localSystemServices\"/>";
    if (build(&svc, &s))
    {
        expect_add("M36-42 S1", CALLER_STD, &svc, E_POLICY_STD);
        ok(!AppxRegistered(CALLER_STD, svc.fam), "OUR RULE (msix-9 M2): refused with no key left\n");
        purge(&svc);
        ok(!service_exists(L"Orm5ApitestSvc"), "M36-42 S1: a refused install left a service behind\n");
        expect_add("M36-42 S1", CALLER_ADMIN, &svc, S_OK);
        check_service(L"Orm5ApitestSvc", SERVICE_DEMAND_START, NULL, svc.full);
        purge(&svc);
        ok(!service_exists(L"Orm5ApitestSvc"), "M36-42 S1: removal left the service behind\n");
    }
    s = base_spec(); s.name = "Orm5.SvcLs";
    s.ext = "<desktop6:Extension Category=\"windows.service\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
            "<desktop6:Service Name=\"Orm5ApitestSvcLs\" StartupType=\"manual\" StartAccount=\"localService\"/></desktop6:Extension>";
    s.caps = "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/>";
    if (build(&svc, &s))
    {
        expect_add("M36-42 S3", CALLER_STD, &svc, E_POLICY_STD);
        purge(&svc);
        expect_add("M36-42 S3", CALLER_ADMIN, &svc, S_OK);
        check_service(L"Orm5ApitestSvcLs", SERVICE_DEMAND_START, L"NT AUTHORITY\\LocalService", svc.full);
        purge(&svc);
        ok(!service_exists(L"Orm5ApitestSvcLs"), "M36-42 S3: removal left the service behind\n");
    }

    /* M36-42 S2 (Windows 10 19045): a service localSystem with only runFullTrust, no service capability, is an invalid manifest (0x80080204) for a standard user
     * and for an elevated administrator alike: the manifest is read before the elevation rule is applied. */
    s = base_spec(); s.name = "Orm5.SvcNoCap";
    s.ext = "<desktop6:Extension Category=\"windows.service\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
            "<desktop6:Service Name=\"Orm5ApitestSvcNc\" StartupType=\"manual\" StartAccount=\"localSystem\"/></desktop6:Extension>";
    if (build(&svc, &s)) std_adm("M36-42 S2", &svc, E_MINVER, E_MINVER);
    ok(!service_exists(L"Orm5ApitestSvcNc"), "M36-42 S2: a refused install left a service behind\n");

    /* OUR RULE (msix-9 M2, landed): a package that declares firewall rules from a non-elevated caller is refused with 0x80073D19 and leaves no key.
     * Windows completes it for a standard user (M36-42 F1, owner decision pending below); this row pins what the system does today. */
    s = base_spec(); s.name = "Orm5.Fw";
    s.pkgext = "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app.exe\">"
               "<desktop2:Rule Direction=\"out\" IPProtocol=\"TCP\" Profile=\"all\"/></desktop2:FirewallRules></desktop2:Extension>";
    if (build(&fw, &s))
    {
        AppxDeploy(CALLER_STD, OP_ADD, fw.path, 0, 0, &d);
        ok(FAILED(d.code), "OUR RULE: a firewall-rule package from a non-elevated caller must be refused, code 0x%08lx\n", (ULONG)d.code);
        ok(d.code == (HRESULT)0x80073D19 && !AppxRegistered(CALLER_STD, fw.fam), "OUR RULE (msix-9 M2): refused with 0x80073D19 and no key left, code 0x%08lx\n", (ULONG)d.code);
        purge(&fw);
    }

    /* Firewall rules.
     * OWNER DECISION PENDING (M36-42 F1, round 36). Windows: a STANDARD user's install of a package whose manifest declares firewall rules for its program
     * COMPLETES and Windows adds machine-wide rules (here one Inbound Allow TCP local ports 49701-49702 and one Outbound Allow UDP remote ports 49701-49702, enabled,
     * profile any, Program = the package's executable under WindowsApps, display name = the package's DisplayName, GUID rule names; the same for an elevated caller).
     * Removal by the registered user removes the rules when the LAST registered user removes the package (two users: the rules stay after the first removal). Ours
     * (coordinator decision MSIX-3): firewall rules only for an install by an elevated administrator; a standard user is refused. Not asserted either way until the owner decides. */
    skip("firewall rules for a standard user (M36-42 F1): OWNER DECISION PENDING, Windows completes and adds machine rules, ours refuses; the elevated install and the rule removal rows wait for the service line\n");
    skip("services and firewall rules from an elevated caller of the vendor shape: P20 measured (completes, service created, removal removes service, rules and folder)\n");
out:
    AppxCleanup();
}

/* a firewall rule of the package: some string value under the firewall's service key names "NitroAppx <full> <n>" */
static BOOL fw_scan(HKEY key, const WCHAR *needle, int depth)
{
    WCHAR name[260], *data;
    DWORD i, nl, dl, type, size = 1500, maxdata, error, tries;
    BOOL found = FALSE;
    HKEY sub;

    data = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (!data) return FALSE;
    for (i = 0; !found; i++)
    {
        for (tries = 0;; tries++)
        {
            nl = _countof(name); dl = (size - 1) * sizeof(WCHAR);
            error = RegEnumValueW(key, i, name, &nl, NULL, &type, (BYTE *)data, &dl);
            if (error != ERROR_MORE_DATA || tries == 2) break;
            /* a value longer than the buffer (or a name longer than 259 units): grow the buffer to the longest value of the key and read it again */
            if (!RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &maxdata, NULL, NULL) && maxdata / sizeof(WCHAR) + 2 > size)
            {
                WCHAR *grown;

                size = maxdata / sizeof(WCHAR) + 2;
                grown = HeapReAlloc(GetProcessHeap(), 0, data, size * sizeof(WCHAR));
                if (!grown) { HeapFree(GetProcessHeap(), 0, data); return FALSE; }
                data = grown;
            }
        }
        if (error == ERROR_NO_MORE_ITEMS) break;
        if (error || type != REG_SZ) continue;              /* a value that could not be read (still too long) is skipped, the scan goes on */
        data[dl / sizeof(WCHAR)] = 0;
        if (wcsstr(data, needle)) found = TRUE;
    }
    HeapFree(GetProcessHeap(), 0, data);
    for (i = 0; !found && depth > 0; i++)
    {
        nl = _countof(name);
        if (RegEnumKeyExW(key, i, name, &nl, NULL, NULL, NULL, NULL)) break;
        if (RegOpenKeyExW(key, name, 0, KEY_READ, &sub)) continue;
        found = fw_scan(sub, needle, depth - 1);
        RegCloseKey(sub);
    }
    return found;
}

static BOOL fw_rule_present(const WCHAR *full)
{
    WCHAR needle[400];
    HKEY key;
    BOOL found = FALSE;

    _snwprintf(needle, _countof(needle), L"NitroAppx %ls ", full);
    needle[_countof(needle) - 1] = 0;
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess", 0, KEY_READ, &key))
    {
        found = fw_scan(key, needle, 4);
        RegCloseKey(key);
    }
    return found;
}

/* a package with a service and a firewall rule (the vendor shape), for the rows of a standard user's removal */
static BOOL build_service_package(PKG *p, const char *name, const char *service)
{
    static char ext[600];
    PKGSPEC s = base_spec();

    s.name = name;
    _snprintf(ext, sizeof(ext), "<desktop6:Extension Category=\"windows.service\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
              "<desktop6:Service Name=\"%s\" StartupType=\"manual\" StartAccount=\"localSystem\"/></desktop6:Extension>", service);
    s.ext = ext;
    s.caps = "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/><rescap:Capability Name=\"localSystemServices\"/>";
    s.pkgext = "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app.exe\">"
               "<desktop2:Rule Direction=\"out\" IPProtocol=\"TCP\" Profile=\"all\"/></desktop2:FirewallRules></desktop2:Extension>";
    return build(p, &s);
}

/* ---------------------------------------------------------------------------------------------- the last holder's removal */

/* What stays and what goes when the users that hold a package remove it. A package nobody provisioned goes with its last holder at
 * once (files, service); a PROVISIONED package stays staged when one user removes it for themselves (a new user still gets it at
 * logon, the removing user does not get it back), and goes with a removal for all users. Windows is not measured for the
 * provisioned cells: VERIFY ON ORACLE. */
START_TEST(AppxLastHolder)
{
    PKG t1, svc;
    PKGSPEC s;
    DEPLOY d;

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;

    /* H1: one user holds it and removes it for themselves: the package goes at once */
    expect_add("H1 setup", CALLER_STD, &t1, S_OK);
    ok(AppxFolderExists(t1.full), "H1: the package folder is missing after the install\n");
    AppxDeploy(CALLER_STD, OP_REMOVE, t1.full, 0, 0, &d);
    EXPECT_CODE("H1 remove by the last holder", CALLER_STD, d, S_OK);
    ok(!AppxRegistered(CALLER_STD, t1.fam), "H1: the package is still registered for the user\n");
    ok(!AppxFolderExists(t1.full), "H1: the package folder of the last holder's removal is still there\n");
    purge(&t1);

    /* H2: two users hold it, the first removes: it stays for the second; then the second removes: it goes */
    expect_add("H2 setup (first user)", CALLER_STD, &t1, S_OK);
    expect_add("H2 setup (second user)", CALLER_STD2, &t1, S_OK);
    AppxDeploy(CALLER_STD, OP_REMOVE, t1.full, 0, 0, &d);
    EXPECT_CODE("H2 first user removes", CALLER_STD, d, S_OK);
    ok(!AppxRegistered(CALLER_STD, t1.fam), "H2: the first user still has the package\n");
    ok(AppxRegistered(CALLER_STD2, t1.fam) && AppxFolderExists(t1.full), "H2: the package went while the second user holds it\n");
    AppxDeploy(CALLER_STD2, OP_REMOVE, t1.full, 0, 0, &d);
    EXPECT_CODE("H2 second user removes", CALLER_STD2, d, S_OK);
    ok(!AppxFolderExists(t1.full), "H2: the package folder is still there after the last holder's removal\n");
    purge(&t1);

    /* H3: a package with a service: the last holder's removal takes the service as well */
    s = base_spec(); s.name = "Orm5.LhSvc";
    s.ext = "<desktop6:Extension Category=\"windows.service\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
            "<desktop6:Service Name=\"Orm5ApitestLhSvc\" StartupType=\"manual\" StartAccount=\"localSystem\"/></desktop6:Extension>";
    s.caps = "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/><rescap:Capability Name=\"localSystemServices\"/>";
    if (build(&svc, &s))
    {
        expect_add("H3 setup", CALLER_ADMIN, &svc, S_OK);
        ok(service_exists(L"Orm5ApitestLhSvc"), "H3: the package's service was not made\n");
        AppxDeploy(CALLER_ADMIN, OP_REMOVE, svc.full, 0, 0, &d);
        EXPECT_CODE("H3 remove by the last holder", CALLER_ADMIN, d, S_OK);
        ok(!AppxFolderExists(svc.full), "H3: the package folder is still there\n");
        ok(!service_exists(L"Orm5ApitestLhSvc"), "H3: the last holder's removal left the service behind\n");
        purge(&svc);
    }

    /* H4: a provisioned package. The one user who holds it removes it for themselves: it stays staged; they do not get it back at
     * their next logon; a user who is new gets it at logon; a removal for all users takes it. */
    AppxDeploy(CALLER_ADMIN, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("H4 stage", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("H4 provision", CALLER_ADMIN, d, S_OK);
    ok(registered_soon(CALLER_ADMIN, t1.fam), "H4: the provisioning user is not registered (waited 15 s)\n");
    AppxDeploy(CALLER_ADMIN, OP_REMOVE, t1.full, 0, 0, &d);
    EXPECT_CODE("H4 the only holder removes a provisioned package", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "H4: the removing user still has the package\n");
    ok(AppxFolderExists(t1.full), "H4: a provisioned package went with its only holder's removal for themselves\n");
    AppxDeploy(CALLER_ADMIN, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("H4 the removing user's next logon", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "H4: the removing user got the package back at their logon\n");
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("H4 a new user's logon", CALLER_STD2, d, S_OK);
    ok(AppxRegistered(CALLER_STD2, t1.fam), "H4: a new user did not get the provisioned package at logon\n");
    AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, t1.full, 0x80000, 0, &d);
    EXPECT_CODE("H4 removal for all users", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_STD2, t1.fam), "H4: the new user still has the package after the removal for all users\n");
    ok(!AppxFolderExists(t1.full), "H4: the package folder is still there after the removal for all users\n");
    purge(&t1);

    /* H5 - H7: a standard user who holds a package that has a service and a firewall rule. The service's rule is the last holder's removal
     * deleting them; a removal that cannot collect the package (the provisioning keeps it) is the user's to ask for. Windows is not
     * measured for any of these cells: VERIFY ON ORACLE (NOTE-WINDOWS-CELLS). */
    if (build_service_package(&svc, "Orm5.LhStd", "Orm5ApitestLhStd"))
    {
        AppxDeploy(CALLER_ADMIN, OP_STAGE, svc.path, 0, 0, &d);
        EXPECT_CODE("H5 stage", CALLER_ADMIN, d, S_OK);
        ok(service_exists(L"Orm5ApitestLhStd") && fw_rule_present(svc.full), "H5: the staged package has no service or no rule (%d %d)\n", service_exists(L"Orm5ApitestLhStd"), fw_rule_present(svc.full));
        AppxDeploy(CALLER_ADMIN, OP_PROVISION, svc.fam, 0, 0, &d);
        EXPECT_CODE("H5 provision", CALLER_ADMIN, d, S_OK);
        ok(registered_soon(CALLER_ADMIN, svc.fam), "H5: the provisioning user is not registered (waited 15 s)\n");
        AppxDeploy(CALLER_STD, OP_LOGON, L"", 0, 0, &d);
        EXPECT_CODE("H5 the standard user's logon", CALLER_STD, d, S_OK);
        ok(AppxRegistered(CALLER_STD, svc.fam), "H5: the standard user did not get the provisioned package at logon\n");

        /* H5: provisioned + service + rule: the standard user's removal for himself completes; the package, the service and the rule stay;
         * he does not get it back at logon; the other user keeps it */
        AppxDeploy(CALLER_STD, OP_REMOVE, svc.full, 0, 0, &d);
        EXPECT_CODE("H5 removal for oneself of a provisioned package with a service", CALLER_STD, d, S_OK);
        ok(!AppxRegistered(CALLER_STD, svc.fam), "H5: the standard user still has the package\n");
        ok(AppxFolderExists(svc.full), "H5: the package folder went with a removal that the provisioning keeps\n");
        ok(service_exists(L"Orm5ApitestLhStd"), "H5: the service went with a removal that the provisioning keeps\n");
        ok(fw_rule_present(svc.full), "H5: the firewall rule went with a removal that the provisioning keeps\n");
        ok(AppxRegistered(CALLER_ADMIN, svc.fam), "H5: the other user lost the package\n");
        AppxDeploy(CALLER_STD, OP_LOGON, L"", 0, 0, &d);
        EXPECT_CODE("H5 the standard user's next logon", CALLER_STD, d, S_OK);
        ok(!AppxRegistered(CALLER_STD, svc.fam), "H5: the standard user got the package back at logon\n");

        /* H6: the same package for a second standard user, asked for ALL users: refused, nothing changes */
        AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
        EXPECT_CODE("H6 the second standard user's logon", CALLER_STD2, d, S_OK);
        ok(AppxRegistered(CALLER_STD2, svc.fam), "H6: the second standard user did not get the provisioned package at logon\n");
        AppxDeploy(CALLER_STD2, OP_REMOVE_ALL, svc.full, 0x80000, 0, &d);
        ok(FAILED(d.code), "H6: a standard user's removal for all users completed, code 0x%08lx\n", (ULONG)d.code);
        ok(AppxRegistered(CALLER_STD2, svc.fam) && AppxRegistered(CALLER_ADMIN, svc.fam), "H6: a refused removal for all users changed the registrations\n");
        ok(AppxFolderExists(svc.full) && service_exists(L"Orm5ApitestLhStd") && fw_rule_present(svc.full), "H6: a refused removal for all users changed the package\n");

        /* H7: not provisioned any more (the registrations stay): the standard user's removal for himself is still refused, whoever else holds it */
        AppxDeploy(CALLER_ADMIN, OP_DEPROVISION, svc.fam, 0, 0, &d);
        EXPECT_CODE("H7 deprovision", CALLER_ADMIN, d, S_OK);
        AppxDeploy(CALLER_STD2, OP_REMOVE, svc.full, 0, 0, &d);
        EXPECT_CODE("H7 removal of a package that is not provisioned and has a service", CALLER_STD2, d, E_POLICY_STD);
        ok(AppxRegistered(CALLER_STD2, svc.fam), "H7: the refused removal took the registration\n");
        ok(AppxFolderExists(svc.full) && service_exists(L"Orm5ApitestLhStd") && fw_rule_present(svc.full), "H7: the refused removal changed the package\n");

        /* the administrator's removal as the last holder takes everything */
        AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, svc.full, 0x80000, 0, &d);
        EXPECT_CODE("H7 cleanup, removal for all users", CALLER_ADMIN, d, S_OK);
        ok(!AppxFolderExists(svc.full) && !service_exists(L"Orm5ApitestLhStd") && !fw_rule_present(svc.full), "H7: the removal for all users left the package, the service or the rule\n");
        purge(&svc);
    }
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- the programs list's view of the packages */

/* What appwiz.cpl uses of the deployment client: one row per package registered for the calling user (display name, publisher,
 * version), and the removal for this user, waited for. Own packages only. */
START_TEST(AppxUserPackages)
{
    PKG t1;
    PKGSPEC s;
    HMODULE client;
    PAPPXGETUSERPACKAGES get;
    PAPPXREMOVEPACKAGEFORUSER remove;
    APPX_USER_PACKAGE *list;
    DWORD count, i, rows, error;

    if (!setup(TRUE, TRUE)) goto out;
    client = LoadLibraryW(L"appxdeploymentclient.dll");
    get = client ? (PAPPXGETUSERPACKAGES)GetProcAddress(client, "AppxGetUserPackages") : NULL;
    remove = client ? (PAPPXREMOVEPACKAGEFORUSER)GetProcAddress(client, "AppxRemovePackageForUser") : NULL;
    ok(get && remove, "the client has no AppxGetUserPackages / AppxRemovePackageForUser\n");
    if (!get || !remove) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;

    expect_add("U1 setup", CALLER_ADMIN, &t1, S_OK);
    list = NULL;
    error = get(&list, &count);
    ok(error == ERROR_SUCCESS, "U1: AppxGetUserPackages: %lu\n", error);
    for (i = rows = 0; !error && i < count; i++)
        if (!lstrcmpiW(list[i].FullName, t1.full))
        {
            rows++;
            ok(list[i].DisplayName[0] && list[i].Publisher[0], "U1: empty display name or publisher: [%ls] [%ls]\n", list[i].DisplayName, list[i].Publisher);
            ok(!lstrcmpW(list[i].DisplayName, L"orm5"), "U1: the display name is not the application's (the package name when the record is not read): [%ls]\n", list[i].DisplayName);
            ok(list[i].VersionHigh || list[i].VersionLow, "U1: no version\n");
        }
    ok(rows == 1, "U1: %lu rows for the package, one expected\n", rows);
    if (list) HeapFree(GetProcessHeap(), 0, list);

    error = remove(L"Orm5.NoSuch_1.0.0.0_neutral__8wekyb3d8bbwe");
    ok(error != ERROR_SUCCESS, "U2: the removal of a package that is not the user's completed\n");

    error = remove(t1.full);
    ok(error == ERROR_SUCCESS, "U3: the removal for this user: %lu\n", error);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "U3: the package is still registered for the user\n");
    list = NULL;
    error = get(&list, &count);
    for (i = rows = 0; !error && i < count; i++)
        if (!lstrcmpiW(list[i].FullName, t1.full)) rows++;
    ok(!rows, "U3: the list still has the removed package\n");
    if (list) HeapFree(GetProcessHeap(), 0, list);
    ok(!AppxFolderExists(t1.full), "U3: the package folder of the last holder's removal is still there\n");
    purge(&t1);
    FreeLibrary(client);
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- running, second user, folder access */

static FILETIME folder_ctime(const WCHAR *full)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    WCHAR p[MAX_PATH];
    FILETIME z = {0, 0};
    AppxFolderPath(full, p);
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &fa)) return z;
    return fa.ftCreationTime;
}

static BYTE first_byte(const WCHAR *full)
{
    WCHAR p[MAX_PATH];
    HANDLE h;
    BYTE b = 0;
    DWORD got;
    AppxFolderPath(full, p);
    lstrcatW(p, L"\\data\\a.txt");
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, &b, 1, &got, NULL);
    CloseHandle(h);
    return b;
}

/* running, asked by the user who started it (a process of a standard user is not always open to the administrator) */
static BOOL alive_as(CALLER who, DWORD pid)
{
    DEPLOY d;
    WCHAR arg[16];

    _snwprintf(arg, _countof(arg), L"%lu", pid);
    AppxDeploy(who, OP_ALIVE, arg, 0, 0, &d);
    return d.done && d.found;
}

START_TEST(AppxHold)
{
    /* The payload program of the test packages (app.exe is a copy of this program): waits until the flag file is gone */
    WCHAR flag[MAX_PATH], win[MAX_PATH];
    int i;
    GetWindowsDirectoryW(win, MAX_PATH);
    _snwprintf(flag, MAX_PATH, L"%ls\\Temp\\AppxApitest\\hold.flag", win);
    for (i = 0; i < 1200 && GetFileAttributesW(flag) != INVALID_FILE_ATTRIBUTES; i++) Sleep(100);
}

START_TEST(AppxRunning)
{
    PKG t1, t1b;
    PKGSPEC s;
    DEPLOY d, d2;
    FILETIME c1, c2;
    WCHAR flag[MAX_PATH], cmd[MAX_PATH * 2], exe[MAX_PATH];
    HANDLE h;
    DWORD pid;

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;
    s = base_spec(); s.payload = "y";
    if (!build(&t1b, &s)) goto out;

    /* P17: a second user installs the same file; another payload under the same full name is refused */
    expect_add("P17 first user", CALLER_STD, &t1, S_OK);
    c1 = folder_ctime(t1.full);
    expect_add("P17 second user, same file", CALLER_STD2, &t1, S_OK);
    c2 = folder_ctime(t1.full);
    ok(CompareFileTime(&c1, &c2) == 0, "P17: the package folder was created again by the second install\n");
    d = add(CALLER_STD2, &t1b);
    EXPECT_CODE("P17 second user, same full name, other payload", CALLER_STD2, d, E_POLICY_STD);
    ok(first_byte(t1.full) == 'x', "P17: the content of the installed package changed (first byte 0x%02x)\n", first_byte(t1.full));
    purge(&t1);

    /* P18: file operations on the package folder (std first, the elevated delete changes the folder, so it is last) */
    expect_add("P18 setup", CALLER_STD, &t1, S_OK);
    {
        WCHAR dir[MAX_PATH], app[MAX_PATH];
        AppxFolderPath(t1.full, dir);
        _snwprintf(app, MAX_PATH, L"%ls\\app.exe", dir);
        AppxDeploy(CALLER_STD, OP_FILEOPS, app, 0, 0, &d);
        ok(d.done && d.fe[0] == 0, "P18 standard user: open app.exe for read: error %lu, expected 0\n", d.fe[0]);
        ok(d.fe[1] == ERROR_ACCESS_DENIED, "P18 standard user: open for write: error %lu, expected 5\n", d.fe[1]);
        ok(d.fe[2] == ERROR_ACCESS_DENIED, "P18 standard user: create a file in the package folder: error %lu, expected 5\n", d.fe[2]);
        ok(d.fe[3] == ERROR_ACCESS_DENIED, "P18 standard user: create a directory: error %lu, expected 5\n", d.fe[3]);
        ok(d.fe[4] == ERROR_ACCESS_DENIED, "P18 standard user: delete app.exe: error %lu, expected 5\n", d.fe[4]);
        /* the measured elevated rows used a package that the elevated user installed itself */
        purge(&t1);
        expect_add("P18 setup (elevated install)", CALLER_ADMIN, &t1, S_OK);
        AppxDeploy(CALLER_ADMIN, OP_FILEOPS, app, 0, 0, &d2);
        ok(d2.done && d2.fe[0] == 0, "P18 elevated: open app.exe for read: error %lu, expected 0\n", d2.fe[0]);
        ok(d2.fe[1] == ERROR_ACCESS_DENIED, "P18 elevated: open for write: error %lu, expected 5\n", d2.fe[1]);
        ok(d2.fe[2] == ERROR_ACCESS_DENIED, "P18 elevated: create a file in the package folder: error %lu, expected 5\n", d2.fe[2]);
        /* measured (R33): over an ssh logon of the administrator both succeed; in an interactive elevated task of the same
         * account (this test, run by the harness or by hand) Windows 10 answers 5 for both (the folder ACL gives the
         * Administrators read access only). Both answers are accepted. */
        ok(d2.fe[3] == 0 || d2.fe[3] == ERROR_ACCESS_DENIED, "P18 elevated: create a directory: error %lu, expected 0 (ssh logon) or 5 (interactive task)\n", d2.fe[3]);
        ok(d2.fe[4] == 0 || d2.fe[4] == ERROR_ACCESS_DENIED, "P18 elevated: delete app.exe: error %lu, expected 0 (ssh logon) or 5 (interactive task)\n", d2.fe[4]);
    }
    purge(&t1);

    /* P13: removal while the package's process runs: the call completes, the process lives on, the folder is gone */
    _snwprintf(flag, MAX_PATH, L"%ls\\hold.flag", AppxWorkDir());
    h = CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    lstrcpyW(exe, L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\orm5probe.exe");
    _snwprintf(cmd, MAX_PATH * 2, L"%ls AppxHold", exe);

    expect_add("P13a setup", CALLER_STD, &t1, S_OK);
    AppxDeploy(CALLER_STD, OP_START, cmd, 0, 0, &d);
    pid = d.pid;
    /* R33 P13: the process is started through the execution alias in %LOCALAPPDATA%\Microsoft\WindowsApps */
    ok(pid != 0, "P13a: the alias process did not start: 0x%08lx\n", (ULONG)d.code);
    AppxDeploy(CALLER_STD, OP_REMOVE, t1.full, 0, 0, &d);
    EXPECT_CODE("P13a standard user removes its own package while it runs", CALLER_STD, d, S_OK);
    ok(pid && alive_as(CALLER_STD, pid), "P13a: the process of the package did not survive the removal\n");
    ok(!AppxFolderExists(t1.full), "P13a: the package folder is still listed after the removal\n");
    if (pid) AppxKillPid(pid);
    purge(&t1);

    expect_add("P13b setup", CALLER_STD, &t1, S_OK);
    AppxDeploy(CALLER_STD, OP_START, cmd, 0, 0, &d);
    pid = d.pid;
    /* R33 P13: the process is started through the execution alias in %LOCALAPPDATA%\Microsoft\WindowsApps */
    ok(pid != 0, "P13b: the alias process did not start: 0x%08lx\n", (ULONG)d.code);
    AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, t1.full, 0x80000, 0, &d);
    EXPECT_CODE("P13b elevated RemoveForAllUsers while it runs", CALLER_ADMIN, d, S_OK);
    ok(pid && alive_as(CALLER_STD, pid), "P13b: the process of the package did not survive the removal\n");
    ok(!AppxFolderExists(t1.full), "P13b: the package folder is still listed after the removal\n");
    if (pid) AppxKillPid(pid);
    purge(&t1);
    skip("P19 (update over a running package, ForceApplicationShutdown): measured, not asserted here; the old process lives on\n");
    DeleteFileW(flag);
out:
    AppxCleanup();
}


/* ---------------------------------------------------------------------------------------------- execution aliases */

START_TEST(AppxAlias)
{
    PKG t1;
    PKGSPEC s;
    DEPLOY d;
    WCHAR arg[300], flag[MAX_PATH], win[MAX_PATH], exp_family[200], exp_aumid[260];
    HANDLE h;
    size_t i;
    DWORD pid, kept[4] = { 0 }, nkept = 0;
    static const struct { char mode; const char *row; DWORD error; } v[] =
    {
        { 'c', "A9 the unchanged data in another folder", 0 },
        { 'o', "A10 the target is a program outside the package folder", ERROR_CANT_ACCESS_FILE },
        { 'f', "A11 the family name is not a package", ERROR_CANT_ACCESS_FILE },
        { 'u', "A21 the target climbs out of the package folder with \\..\\", ERROR_CANT_ACCESS_FILE },
        { 'l', "A22 the target climbs out of the package folder with /../", ERROR_CANT_ACCESS_FILE },
        { 'a', "A23 the target names an alternate stream", ERROR_CANT_ACCESS_FILE },
        { 't', "A24 the target ends in a dot", ERROR_CANT_ACCESS_FILE },
        { 'd', "A25 the target has a device prefix", ERROR_CANT_ACCESS_FILE },
    };

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;
    GetWindowsDirectoryW(win, MAX_PATH);
    _snwprintf(flag, MAX_PATH, L"%ls\\Temp\\AppxApitest\\hold.flag", win);
    h = CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    _snwprintf(arg, _countof(arg), L"orm5probe.exe|%ls", t1.fam);
    _snwprintf(exp_family, _countof(exp_family), L"%ls", t1.fam);
    _snwprintf(exp_aumid, _countof(exp_aumid), L"%ls!App0", t1.fam);

    /* A1: before the install there is nothing */
    AppxDeploy(CALLER_STD, OP_ALIAS, arg, 0, 0, &d);
    ok(d.done && d.alAttr == INVALID_FILE_ATTRIBUTES, "A1: the alias is there before the install (attributes 0x%08lx)\n", d.alAttr);

    expect_add("A2 setup", CALLER_STD, &t1, S_OK);
    AppxDeploy(CALLER_STD, OP_ALIAS, arg, 0, 0, &d);
    /* measured on Windows 10: a 0-byte file with the reparse point attribute, which CreateFile refuses with 1920 */
    ok(d.done && d.alAttr != INVALID_FILE_ATTRIBUTES && (d.alAttr & FILE_ATTRIBUTE_REPARSE_POINT) && !(d.alAttr & FILE_ATTRIBUTE_DIRECTORY),
       "A2: the alias is not a reparse point file after the install (attributes 0x%08lx)\n", d.alAttr);
    ok(d.alSize == 0, "A2: the alias has %lu bytes, expected 0\n", d.alSize);
    ok(d.alOpenErr == ERROR_CANT_ACCESS_FILE, "A2: opening the alias for read gave %lu, expected 1920\n", d.alOpenErr);
    /* A3: the reparse data: tag 0x8000001B, version 3, family, AUMID, target, "0" */
    ok(d.alTag == 0x8000001B, "A3: reparse tag 0x%08lx, expected 0x8000001B\n", d.alTag);
    ok(d.alVersion == 3, "A3: version %lu, expected 3\n", d.alVersion);
    ok(d.alStrings == 4, "A3: %lu strings, expected 4\n", d.alStrings);
    if (d.alStrings == 4)
    {
        WCHAR want[MAX_PATH * 2], dir[MAX_PATH];

        ok(!lstrcmpW(d.als[0], exp_family), "A3: family name '%ls', expected '%ls'\n", d.als[0], exp_family);
        ok(!lstrcmpW(d.als[1], exp_aumid), "A3: application user model id '%ls', expected '%ls'\n", d.als[1], exp_aumid);
        AppxFolderPath(t1.full, dir);
        _snwprintf(want, _countof(want), L"%ls\\app.exe", dir);
        ok(!lstrcmpiW(d.als[2], want), "A3: target '%ls', expected '%ls'\n", d.als[2], want);
        ok(!lstrcmpW(d.als[3], L"0"), "A3: application type '%ls', expected '0'\n", d.als[3]);
    }
    /* A4: the twin in the family's folder: its own file with the same data */
    ok(d.alDirAttr != INVALID_FILE_ATTRIBUTES && (d.alDirAttr & FILE_ATTRIBUTE_DIRECTORY), "A4: no folder of the family (attributes 0x%08lx)\n", d.alDirAttr);
    ok(d.alTwinAttr != INVALID_FILE_ATTRIBUTES && (d.alTwinAttr & FILE_ATTRIBUTE_REPARSE_POINT), "A4: no alias in the folder of the family (0x%08lx)\n", d.alTwinAttr);
    ok(d.alTwinTag == 0x8000001B && d.alTwinSame, "A4: the twin has tag 0x%08lx, same data %lu\n", d.alTwinTag, d.alTwinSame);
    /* the other standard user has no alias: it is the user's own */
    AppxDeploy(CALLER_STD2, OP_ALIAS, arg, 0, 0, &d);
    ok(d.done && d.alAttr == INVALID_FILE_ATTRIBUTES, "A5: another user who did not install has the alias (attributes 0x%08lx)\n", d.alAttr);

    /* A6 to A8: started through the alias by its full path, by its bare name (PATH) and by the name with the extension left out */
    {
        static const WCHAR *const starts[] =
        {
            L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\orm5probe.exe AppxHold",
            L"orm5probe.exe AppxHold",
            L"orm5probe AppxHold"
        };
        for (i = 0; i < ARRAYSIZE(starts); i++)
        {
            AppxDeploy(CALLER_STD, OP_START, starts[i], 0, 0, &d);
            pid = d.pid;
            ok(pid != 0, "A%u: the start of '%ls' failed: 0x%08lx\n", (unsigned)(6 + i), starts[i], (ULONG)d.code);
            if (pid)
            {
                ok(d.status != 99, "A%u: the process of '%ls' is gone 1.5 s after the start (exit code 0x%08lx)\n", (unsigned)(6 + i), starts[i],
                   (ULONG)d.extended);
                AppxKillPid(pid);
                kept[nkept++] = pid;
            }
        }
    }

    /* A9 to A11: copies of the data in a scratch folder (the start through the alias itself is P13) */
    for (i = 0; i < ARRAYSIZE(v); i++)
    {
        _snwprintf(arg, _countof(arg), L"%c|orm5probe.exe|%ls", v[i].mode, t1.fam);
        AppxDeploy(CALLER_STD, OP_ALIAS_START, arg, 0, 0, &d);
        pid = d.pid;
        if (!v[i].error)
            ok(pid != 0, "%s: the process did not start: 0x%08lx\n", v[i].row, (ULONG)d.code);
        else
        {
            ok(pid == 0, "%s: the process started\n", v[i].row);
            ok(d.code == HRESULT_FROM_WIN32(v[i].error), "%s: error 0x%08lx, expected 0x%08lx\n", v[i].row, (ULONG)d.code, (ULONG)HRESULT_FROM_WIN32(v[i].error));
        }
        if (pid) AppxKillPid(pid);
    }

    /* A26 to A28: the package is registered for the first standard user only. A copy of its alias in the folder every user
     * reads starts for that user and is refused with 1920 for the second one (measured on Windows 10: the folder of the
     * package is there for both, the registration is not) */
    _snwprintf(arg, _countof(arg), L"w|orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_STD, OP_ALIAS_START, arg, 0, 0, &d);
    EXPECT_CODE("A26 the copy is written", CALLER_STD, d, S_OK);
    _snwprintf(arg, _countof(arg), L"r|orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_STD2, OP_ALIAS_START, arg, 0, 0, &d);
    ok(d.pid == 0, "A27: the package is not registered for the second user and its program started\n");
    if (d.pid) AppxKillPid(d.pid);
    ok(d.code == HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE), "A27: second user: 0x%08lx, expected 0x%08lx\n", (ULONG)d.code,
       (ULONG)HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE));
    AppxDeploy(CALLER_STD, OP_ALIAS_START, arg, 0, 0, &d);
    ok(d.pid != 0, "A28: the registered user's start of the copy failed: 0x%08lx\n", (ULONG)d.code);
    if (d.pid) AppxKillPid(d.pid);
    /* R3: the elevated test process has no registration and impersonates the first user, who is registered, through a token
     * object that user can open (a lookup that asked the thread's token would read that user's registration and start the
     * program); R3a: the same with the token of ImpersonateLoggedOnUser. Both are refused with 1920. */
    _snwprintf(arg, _countof(arg), L"3|orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
    ok(d.pid == 0, "R3: the process token has no registration, the impersonated user (token open to it) has: the program started\n");
    if (d.pid) AppxKillPid(d.pid);
    ok(d.code == HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE), "R3: 0x%08lx, expected 0x%08lx\n", (ULONG)d.code, (ULONG)HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE));
    ok(d.fe[0] == 1, "R3: the thread does not impersonate the same user at the same level after the call (%lu)\n", d.fe[0]);
    _snwprintf(arg, _countof(arg), L"1|orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
    ok(d.pid == 0, "R3a: the process token has no registration, the impersonated user has: the program started\n");
    if (d.pid) AppxKillPid(d.pid);
    ok(d.code == HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE), "R3a: 0x%08lx, expected 0x%08lx\n", (ULONG)d.code, (ULONG)HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE));
    ok(d.fe[0] == 1, "R3a: the thread does not impersonate the same user at the same level after the call (%lu)\n", d.fe[0]);

    /* A12: removal takes the files and the folder with it, and the name no longer starts anything */
    {
        WCHAR full[200];

        lstrcpyW(full, t1.full);
        AppxDeploy(CALLER_STD, OP_REMOVE, full, 0, 0, &d);
        EXPECT_CODE("A12 the user removes the package", CALLER_STD, d, S_OK);
    }
    /* A31 to A33: whose registration counts (R3, above, is the other half: the elevated test process, with no registration,
     * impersonating the registered first user gets 1920, and that was A30 until it was moved there, where somebody is
     * registered). A plain CreateProcess gives the new process the PROCESS token, whoever the thread impersonates: once the
     * elevated process is registered itself, impersonating the second user (not registered) starts the program. A 32-bit
     * caller (WoW64) is judged like a 64-bit one (the registry view is not the caller's). */
    {
        HRESULT hr;

        AppxDeploy(CALLER_ADMIN, OP_ADD, t1.path, 0, 0, &d);
        hr = d.code;
        ok(hr == S_OK, "A31 setup: the elevated process could not register the package: 0x%08lx\n", (ULONG)hr);
        if (hr == S_OK)
        {
            _snwprintf(arg, _countof(arg), L"2|orm5probe.exe|%ls", t1.fam);
            AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
            ok(d.pid != 0, "A31: the process token has the registration, the impersonated user has not: 0x%08lx\n", (ULONG)d.code);
            if (d.pid) AppxKillPid(d.pid);
            ok(d.fe[0] == 1, "R4-A31: the thread does not impersonate the same user at the same level after the call (%lu)\n", d.fe[0]);
            /* R4 (review): as A31 with the impersonation token open to the impersonated (unregistered) user */
            _snwprintf(arg, _countof(arg), L"4|orm5probe.exe|%ls", t1.fam);
            AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
            ok(d.pid != 0, "R4: the process token has the registration, the impersonated user (token open to it) has not: 0x%08lx\n", (ULONG)d.code);
            if (d.pid) AppxKillPid(d.pid);
            ok(d.fe[0] == 1, "R4: the thread does not impersonate the same user at the same level after the call (%lu)\n", d.fe[0]);
            AppxDeploy(CALLER_ADMIN, OP_REMOVE, t1.full, 0, 0, &d);
        }
    }
    /* A29: the copy again, now that nothing is registered for the user (measured on Windows 10: 1920) */
    _snwprintf(arg, _countof(arg), L"r|orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_STD, OP_ALIAS_START, arg, 0, 0, &d);
    ok(d.pid == 0, "A29: the copy of the alias of a removed package started\n");
    if (d.pid) AppxKillPid(d.pid);
    ok(d.code == HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE), "A29: 0x%08lx, expected 0x%08lx\n", (ULONG)d.code, (ULONG)HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE));
    AppxDeploy(CALLER_STD, OP_ALIAS_START, L"D|orm5probe.exe|x", 0, 0, &d);
    {
        WCHAR win[MAX_PATH], wow[MAX_PATH];

        GetWindowsDirectoryW(win, MAX_PATH);
        _snwprintf(wow, MAX_PATH, L"%ls\\SysWOW64\\cmd.exe", win);
        if (GetFileAttributesW(wow) == INVALID_FILE_ATTRIBUTES)
            skip("A32/A33: no SysWOW64 here\n");
        else
        {
            /* registered for the elevated test process (A31 removed it): its copy of the alias, started by a 32-bit command
             * interpreter of that process (a registered caller) and by the second user (not registered) */
            AppxDeploy(CALLER_ADMIN, OP_ADD, t1.path, 0, 0, &d);
            ok(d.code == S_OK, "A32 setup: the elevated process could not register the package: 0x%08lx\n", (ULONG)d.code);
            _snwprintf(arg, _countof(arg), L"w|orm5probe.exe|%ls", t1.fam);
            AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
            EXPECT_CODE("A32 the copy is written", CALLER_ADMIN, d, S_OK);
            _snwprintf(arg, _countof(arg), L"x|orm5probe.exe|%ls", t1.fam);
            AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
            ok(d.pid != 0, "A32: a 32-bit caller registered for the package: the program did not start (0x%08lx)\n", (ULONG)d.code);
            if (d.pid) AppxKillPid(d.pid);
            AppxDeploy(CALLER_STD2, OP_ALIAS_START, arg, 0, 0, &d);
            ok(d.pid == 0, "A33: a 32-bit caller not registered for the package: the program started\n");
            if (d.pid) AppxKillPid(d.pid);
            _snwprintf(arg, _countof(arg), L"D|orm5probe.exe|%ls", t1.fam);
            AppxDeploy(CALLER_ADMIN, OP_ALIAS_START, arg, 0, 0, &d);
            AppxDeploy(CALLER_ADMIN, OP_REMOVE, t1.full, 0, 0, &d);
        }
    }
    _snwprintf(arg, _countof(arg), L"orm5probe.exe|%ls", t1.fam);
    AppxDeploy(CALLER_STD, OP_ALIAS, arg, 0, 0, &d);
    ok(d.alAttr == INVALID_FILE_ATTRIBUTES, "A12: the alias is still there after the removal (0x%08lx)\n", d.alAttr);
    ok(d.alTwinAttr == INVALID_FILE_ATTRIBUTES, "A12: the alias in the family folder is still there (0x%08lx)\n", d.alTwinAttr);
    ok(d.alDirAttr == INVALID_FILE_ATTRIBUTES, "A12: the folder of the family is still there (0x%08lx)\n", d.alDirAttr);
    purge(&t1);
    DeleteFileW(flag);
    /* the programs wait for the flag: they are gone a moment after it is */
    for (i = 0; i < nkept; i++)
    {
        DWORD n;

        for (n = 0; n < 100 && alive_as(CALLER_STD, kept[i]); n++) Sleep(100);
        ok(n < 100, "A13: the program %lu is still running 10 s after the flag file is gone\n", kept[i]);
    }
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- asynchronous shape */

START_TEST(AppxAsync)
{
    PKG t1, bad, uns, big;
    PKGSPEC s;
    DEPLOY d;
    int i;
    static const DWORD cancelAt[2] = {300, 600};

    if (!setup(FALSE, TRUE)) goto out;

    /* P16: a good package, called from this (multi-threaded apartment) thread */
    s = base_spec();
    if (build(&t1, &s))
    {
        d = add(CALLER_ADMIN, &t1);
        EXPECT_CODE("P16 good package", CALLER_ADMIN, d, S_OK);
        ok(d.status == 1, "P16: status %d, expected Completed (1)\n", d.status);
        ok(d.errorCode == 0, "P16: ErrorCode 0x%08lx, expected 0\n", (ULONG)d.errorCode);
        ok(d.haveResult && d.extended == 0, "P16: result %d, ExtendedErrorCode 0x%08lx, expected a result with 0\n", d.haveResult, (ULONG)d.extended);
        ok(d.textEmpty, "P16: ErrorText of a successful result is not empty\n");
        ok(d.activityId, "P16: ActivityId is the null GUID\n");
        ok(d.progressCalls > 0, "P16: no progress calls (Windows made 16)\n");
        ok(d.firstState == 0, "P16: first progress state %lu, expected Queued (0)\n", d.firstState);
        ok(d.lastState == 1 && d.lastPercent == 100, "P16: last progress %lu/%lu, expected Processing/100\n", d.lastState, d.lastPercent);
        ok(d.monotonic, "P16: a percentage went down inside a state\n");
        ok(AppxRegistered(CALLER_ADMIN, t1.fam), "P16: not registered after the completed operation\n");
        purge(&t1);
    }

    /* P16 error path, unsigned: no progress, Error, 0x800B0100, a result with the same code and a text */
    s = base_spec(); s.sign = 0;
    if (build(&uns, &s))
    {
        d = add(CALLER_ADMIN, &uns);
        ok(d.status == 3, "P16 unsigned: status %d, expected Error (3)\n", d.status);
        ok(d.errorCode == (HRESULT)E_NOT_SIGNED, "P16 unsigned: ErrorCode 0x%08lx, expected 0x800B0100\n", (ULONG)d.errorCode);
        ok(d.progressCalls == 0, "P16 unsigned: %lu progress calls, expected none\n", d.progressCalls);
        ok(d.haveResult && d.extended == (HRESULT)E_NOT_SIGNED, "P16 unsigned: result %d, ExtendedErrorCode 0x%08lx, expected a result with 0x800B0100\n", d.haveResult, (ULONG)d.extended);
        ok(!d.textEmpty, "P16 unsigned: ErrorText is empty\n");
        ok(d.activityId, "P16 unsigned: ActivityId is the null GUID\n");
        ok(!AppxRegistered(CALLER_ADMIN, uns.fam), "P16 unsigned: registered\n");
        purge(&uns);
    }

    /* P16 bad block hash: progress up to Processing/20, then Error 0x80080207 */
    s = base_spec(); s.corruptBlock = 1;
    if (build(&bad, &s))
    {
        d = add(CALLER_ADMIN, &bad);
        ok(d.status == 3 && d.errorCode == (HRESULT)E_BLOCKMAP_HASH_ADM, "P16 bad block hash: status %d ErrorCode 0x%08lx, expected Error 0x80080207\n", d.status, (ULONG)d.errorCode);
        /* Windows made 9 calls up to 20 % for the measured package and 7 up to 12 % for this smaller one: the point where the
         * block hash is checked depends on the size, so only the shape is asserted */
        ok(d.progressCalls > 0 && d.lastState == 1 && d.maxPercent < 100, "P16 bad block hash: %lu progress calls, up to state %lu / %lu %%, expected Processing, below 100 %%\n", d.progressCalls, d.lastState, d.maxPercent);
        ok(d.haveResult && d.extended == (HRESULT)E_BLOCKMAP_HASH_ADM && !d.textEmpty, "P16 bad block hash: result shape\n");
        purge(&bad);
    }

    /* P16 cancel during a 200 MB install, at 300 ms and 600 ms: Cancel returns at once with status Started, the operation
     * then ends Canceled with ExtendedErrorCode 0x80073CF8 and nothing is left. Cancel at 99 % completes the install in
     * Windows (timing bound, not asserted). */
    s = base_spec(); s.version = "1.0.2.0"; s.bigSize = 200u * 1024 * 1024;
    if (build(&big, &s))
    {
        for (i = 0; i < 2; i++)
        {
            AppxDeploy(CALLER_ADMIN, OP_ADD, big.path, 0, cancelAt[i], &d);
            ok(d.statusAfterCancel == 0, "P16 cancel at %lu ms: status right after Cancel %d, expected Started (0)\n", cancelAt[i], d.statusAfterCancel);
            ok(d.status == 2, "P16 cancel at %lu ms: final status %d, expected Canceled (2)\n", cancelAt[i], d.status);
            ok(d.errorCode == 0, "P16 cancel: ErrorCode 0x%08lx, expected 0\n", (ULONG)d.errorCode);
            ok(d.haveResult && d.extended == (HRESULT)E_CANCELED, "P16 cancel: ExtendedErrorCode 0x%08lx, expected 0x80073CF8\n", (ULONG)d.extended);
            ok(!d.textEmpty, "P16 cancel: ErrorText is empty\n");
            ok(!AppxRegistered(CALLER_ADMIN, big.fam), "P16 cancel: the package is registered\n");
            ok(!AppxFolderExists(big.full), "P16 cancel: the package folder was left\n");
            purge(&big);
        }
    }
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- package family names */

typedef struct { UINT32 reserved; UINT32 processorArchitecture; ULONGLONG version; PWSTR name; PWSTR publisher; PWSTR resourceId; PWSTR publisherId; } PKGID;
typedef LONG (WINAPI *PFN_FAMILY)(const PKGID *, UINT32 *, PWSTR);

START_TEST(AppxNames)
{
    static const struct { const char *publisher; const char *id; } v[] =
    {
        {"CN=Orm5Probe", "0p58frx9e3epj"}, {"Orm5Probe", "7bem0njzk3k7t"}, {"cn=orm5probe", "r53qv65rb2gdc"},
        {"CN=A, O=B", "y533yccfq58st"}, {"CN=A,O=B", "853dx2g92f54w"}, {"CN=\"A,B\"", "9024f7jgfay2j"},
        {"CN=A;O=B", "b1ysh83d4a3aa"}, {"not a dn at all", "yc8jrfsaym0m0"}, {"CN=Orm5Probe ", "ekkg3byet6yj8"},
        {" CN=Orm5Probe", "c5vxa00av7bm0"},
    };
    PFN_FAMILY pFamily = (PFN_FAMILY)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "PackageFamilyNameFromId");
    int i;

    /* P23: the id is hashed as given (case, spaces and separators all change it) */
    for (i = 0; i < (int)(sizeof(v) / sizeof(v[0])); i++)
    {
        char id[16];
        AppxPublisherId(v[i].publisher, id);
        ok(!strcmp(id, v[i].id), "P23: publisher id of \"%s\" is %s, expected %s\n", v[i].publisher, id, v[i].id);
    }
    ok(pFamily != NULL, "P23: kernel32 has no PackageFamilyNameFromId\n");
    if (pFamily)
    {
        for (i = 0; i < (int)(sizeof(v) / sizeof(v[0])); i++)
        {
            WCHAR pub[100], fam[100], want[100];
            PKGID pid;
            UINT32 len = 100;
            LONG rc;
            MultiByteToWideChar(CP_UTF8, 0, v[i].publisher, -1, pub, 100);
            memset(&pid, 0, sizeof(pid));
            pid.processorArchitecture = 9;   /* x64 */
            pid.name = (PWSTR)L"Orm5.Probe";
            pid.publisher = pub;
            pid.resourceId = (PWSTR)L"";
            rc = pFamily(&pid, &len, fam);
            _snwprintf(want, 100, L"Orm5.Probe_%S", v[i].id);
            ok(rc == 0 && !lstrcmpW(fam, want), "P23: PackageFamilyNameFromId(\"%s\") rc %ld family %ls, expected %ls\n", v[i].publisher, rc, fam, want);
        }
        {
            PKGID pid;
            WCHAR fam[100];
            UINT32 len = 100;
            memset(&pid, 0, sizeof(pid));
            pid.processorArchitecture = 9;
            pid.name = (PWSTR)L"Orm5.Probe";
            pid.publisher = (PWSTR)L"";
            pid.resourceId = (PWSTR)L"";
            ok(pFamily(&pid, &len, fam) == ERROR_INVALID_PARAMETER, "P23: an empty publisher must fail with 87\n");
        }
    }
}

/* ---------------------------------------------------------------------------------------------- the second process */

START_TEST(AppxWorker)
{
    /* Started by the other tests in the account of a standard user; does nothing when run by hand */
    AppxWorkerMain();
}

/* Housekeeping, not a test: remove the packages named in APPX_PURGE (full names, ';' between) for all users. Leftovers of an
 * interrupted run of the groups above make later rows fail with "package already exists". */
START_TEST(AppxPurge)
{
    WCHAR list[4096], *name, *next;

    if (!GetEnvironmentVariableW(L"APPX_PURGE", list, ARRAYSIZE(list))) return;
    if (!setup(FALSE, FALSE)) goto out;
    for (name = list; name && *name; name = next)
    {
        next = wcschr(name, L';');
        if (next) *next++ = 0;
        {
            DEPLOY d;
            AppxDeploy(CALLER_ADMIN, OP_REMOVE_ALL, name, 0x80000, 0, &d);
            ok(SUCCEEDED(d.code), "%ls: 0x%08lx (call 0x%08lx)\n", name, (ULONG)d.code, (ULONG)d.callHr);
        }
    }
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------------- the queries of the client */

/* What a standard user may ask (W37-07a/b, measured on Windows 10): FindPackage(full name), FindPackages(family) and the all-users
 * FindPackages(name, publisher) are access denied for it, and the client passes the denial on (E_ACCESSDENIED), not an empty result;
 * an elevated administrator is answered. The name and publisher call itself is VERIFY ON ORACLE (the measured calls were the full name,
 * the family and the all-users list). */
START_TEST(AppxFind)
{
    PKG t1;
    PKGSPEC s;
    DEPLOY d;
    WCHAR name_publisher[MAX_PATH];

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;
    expect_add("FIND setup", CALLER_ADMIN, &t1, S_OK);
    _snwprintf(name_publisher, MAX_PATH, L"Orm5.Probe|%hs", AppxCertSubject(0));

    AppxDeploy(CALLER_ADMIN, OP_FIND_FULL, t1.full, 0, 0, &d);
    ok(d.code == S_OK && d.found, "FIND full name, elevated: 0x%08lx found %d\n", (ULONG)d.code, d.found);
    AppxDeploy(CALLER_ADMIN, OP_FIND_FAMILY, t1.fam, 0, 0, &d);
    ok(d.code == S_OK && d.found, "FIND family, elevated: 0x%08lx found %d\n", (ULONG)d.code, d.found);
    AppxDeploy(CALLER_ADMIN, OP_FIND_NAME, name_publisher, 0, 0, &d);
    ok(d.code == S_OK && d.found, "FIND name and publisher, elevated: 0x%08lx found %d\n", (ULONG)d.code, d.found);

    AppxDeploy(CALLER_STD, OP_FIND_FULL, t1.full, 0, 0, &d);
    ok(d.code == (HRESULT)E_ACCESSDENIED_ && !d.found, "FIND full name, standard user: 0x%08lx found %d (access denied expected)\n", (ULONG)d.code, d.found);
    AppxDeploy(CALLER_STD, OP_FIND_FAMILY, t1.fam, 0, 0, &d);
    ok(d.code == (HRESULT)E_ACCESSDENIED_ && !d.found, "FIND family, standard user: 0x%08lx found %d (access denied expected)\n", (ULONG)d.code, d.found);
    AppxDeploy(CALLER_STD, OP_FIND_NAME, name_publisher, 0, 0, &d);
    ok(d.code == (HRESULT)E_ACCESSDENIED_ && !d.found, "FIND name and publisher, standard user: 0x%08lx found %d (access denied expected)\n", (ULONG)d.code, d.found);
    purge(&t1);
out:
    AppxCleanup();
}

/* ---------------------------------------------------------------------------------------- the programs list's packages */

/* The rows the programs list shows for the package with this full name: how many, and the first one */
static DWORD user_package_rows(const WCHAR *full, APPX_USER_PACKAGE *row)
{
    PAPPXGETUSERPACKAGES get;
    HMODULE client = LoadLibraryW(L"appxdeploymentclient.dll");
    APPX_USER_PACKAGE *list = NULL;
    DWORD count = 0, i, rows = 0;

    get = client ? (PAPPXGETUSERPACKAGES)GetProcAddress(client, "AppxGetUserPackages") : NULL;
    if (get && get(&list, &count) == ERROR_SUCCESS)
    {
        for (i = 0; i < count; i++)
        {
            if (lstrcmpiW(list[i].FullName, full)) continue;
            if (!rows && row) *row = list[i];
            rows++;
        }
        if (list) HeapFree(GetProcessHeap(), 0, list);
    }
    if (client) FreeLibrary(client);
    return rows;
}

/* the removal the Uninstall button makes */
static DWORD remove_for_user(const WCHAR *full)
{
    PAPPXREMOVEPACKAGEFORUSER remove;
    HMODULE client = LoadLibraryW(L"appxdeploymentclient.dll");
    DWORD error = ERROR_PROC_NOT_FOUND;

    remove = client ? (PAPPXREMOVEPACKAGEFORUSER)GetProcAddress(client, "AppxRemovePackageForUser") : NULL;
    if (remove) error = remove(full);
    if (client) FreeLibrary(client);
    return error;
}

/* The three fields of a row are the package's own: the name of its application, the common name of the publisher
   (the subject of the test certificate), the version of the identity */
static void check_row_fields(const char *what, const APPX_USER_PACKAGE *row, DWORD high, DWORD low)
{
    WCHAR publisher[64];

    swprintf(publisher, ARRAYSIZE(publisher), L"AppxApitest%lu", GetCurrentProcessId());
    ok(!lstrcmpW(row->DisplayName, L"orm5"), "%s: display name [%ls]\n", what, row->DisplayName);
    ok(!lstrcmpW(row->Publisher, publisher), "%s: publisher [%ls], expected [%ls]\n", what, row->Publisher, publisher);
    ok(row->VersionHigh == high && row->VersionLow == low, "%s: version %lu.%lu.%lu.%lu\n", what,
       row->VersionHigh >> 16, row->VersionHigh & 0xffff, row->VersionLow >> 16, row->VersionLow & 0xffff);
}

/* A package registered for this user is in the list with its three fields; the removal the Uninstall button makes takes it
   out of the list and out of the registration; the same package installed again is listed again */
START_TEST(AppxUserPackagesLife)
{
    PKG t1;
    PKGSPEC s;
    APPX_USER_PACKAGE row;
    DWORD error, round;

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    s.version = "2.3.4.5";
    if (!build(&t1, &s)) goto out;

    ok(!user_package_rows(t1.full, NULL), "L0: the package is listed before it is installed\n");
    for (round = 1; round <= 2; round++)
    {
        expect_add(round == 1 ? "L1 install" : "L4 install again", CALLER_ADMIN, &t1, S_OK);
        memset(&row, 0, sizeof(row));
        ok(user_package_rows(t1.full, &row) == 1, "L%lu: the list does not have exactly one row for the package\n", round == 1 ? 1UL : 4UL);
        check_row_fields(round == 1 ? "L2 fields" : "L4 fields", &row, (2 << 16) | 3, (4 << 16) | 5);

        error = remove_for_user(t1.full);
        ok(error == ERROR_SUCCESS, "L3: the removal for this user: %lu\n", error);
        ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "L3: the package is still registered for the user\n");
        ok(!user_package_rows(t1.full, NULL), "L3: the list still has the removed package\n");
        ok(!AppxFolderExists(t1.full), "L3: the package folder is still there after the last holder's removal\n");
    }
    purge(&t1);
out:
    AppxCleanup();
}

/* A package whose application has no display name is listed by its package name; one whose only application is marked in its
   manifest for no entry in the application list has no row (it is registered for the user all the same) */
START_TEST(AppxUserPackagesRecord)
{
    PKG t1, t2;
    PKGSPEC s;
    APPX_USER_PACKAGE row;
    DWORD error;

    if (!setup(TRUE, TRUE)) goto out;

    s = base_spec();
    s.name = "Orm5.Records";
    s.appName = "";
    if (build(&t1, &s))
    {
        expect_add("R1 install, no display name", CALLER_ADMIN, &t1, S_OK);
        memset(&row, 0, sizeof(row));
        ok(user_package_rows(t1.full, &row) == 1, "R1: a package without a display name is not listed once\n");
        ok(!lstrcmpW(row.DisplayName, L"Orm5.Records"), "R1: the row has the display name [%ls], the package name expected\n", row.DisplayName);
        error = remove_for_user(t1.full);
        ok(error == ERROR_SUCCESS, "R1: the removal for this user: %lu\n", error);
        ok(!user_package_rows(t1.full, NULL), "R1: the list still has the removed package\n");
        purge(&t1);
    }

    s = base_spec();
    s.name = "Orm5.Unlisted";
    s.visualAttr = " AppListEntry=\"none\"";
    if (build(&t2, &s))
    {
        expect_add("R2 install, not for the list", CALLER_ADMIN, &t2, S_OK);
        ok(AppxRegistered(CALLER_ADMIN, t2.fam), "R2: the package is not registered for the user\n");
        ok(!user_package_rows(t2.full, NULL), "R2: a package whose only application is not for the list has a row\n");
        purge(&t2);
    }
out:
    AppxCleanup();
}

/* A provisioned package, removed by the uninstall of the programs list. When another user holds it, the removal is for this user only:
   the row is gone, the package stays installed and provisioned, and the user's logon does not give it back. When this user is the
   only holder (an elevated administrator), the uninstall is the removal for all users: the package is gone from the computer and a
   new user does not get it at logon. */
START_TEST(AppxUserPackagesProvisioned)
{
    PKG t1;
    PKGSPEC s;
    DEPLOY d;
    DWORD error;

    if (!setup(TRUE, TRUE)) goto out;
    s = base_spec();
    if (!build(&t1, &s)) goto out;

    /* two holders */
    AppxDeploy(CALLER_ADMIN, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("V1 stage", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("V1 provision", CALLER_ADMIN, d, S_OK);
    ok(registered_soon(CALLER_ADMIN, t1.fam), "V1: the provisioning user is not registered (waited 15 s)\n");
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("V1 the second user's logon", CALLER_STD2, d, S_OK);
    ok(AppxRegistered(CALLER_STD2, t1.fam), "V1: the second user did not get the provisioned package at logon\n");
    ok(user_package_rows(t1.full, NULL) == 1, "V1: the provisioned package is not listed once\n");

    error = remove_for_user(t1.full);
    ok(error == ERROR_SUCCESS, "V2: the removal for this user: %lu\n", error);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "V2: the package is still registered for the user\n");
    ok(!user_package_rows(t1.full, NULL), "V2: the list still has the package after the user removed it\n");
    ok(AppxRegistered(CALLER_STD2, t1.fam), "V2: the other user lost the package\n");
    ok(AppxFolderExists(t1.full), "V2: the package was taken from the computer by a removal for one user\n");

    /* what a restart does for the user */
    AppxDeploy(CALLER_ADMIN, OP_LOGON, L"", 0, 0, &d);
    EXPECT_CODE("V3 the user's logon function", CALLER_ADMIN, d, S_OK);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "V3: the logon function registered the removed package again\n");
    ok(!user_package_rows(t1.full, NULL), "V3: the package is listed again after the logon function\n");

    AppxDeploy(CALLER_ADMIN, OP_DEPROVISION, t1.fam, 0, 0, &d);
    purge(&t1);

    /* the only holder */
    AppxDeploy(CALLER_ADMIN, OP_STAGE, t1.path, 0, 0, &d);
    EXPECT_CODE("V4 stage", CALLER_ADMIN, d, S_OK);
    AppxDeploy(CALLER_ADMIN, OP_PROVISION, t1.fam, 0, 0, &d);
    EXPECT_CODE("V4 provision", CALLER_ADMIN, d, S_OK);
    ok(registered_soon(CALLER_ADMIN, t1.fam), "V4: the provisioning user is not registered (waited 15 s)\n");
    error = remove_for_user(t1.full);
    ok(error == ERROR_SUCCESS, "V4: the removal of the only holder: %lu\n", error);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "V4: the package is still registered for the user\n");
    ok(!user_package_rows(t1.full, NULL), "V4: the list still has the package\n");
    AppxDeploy(CALLER_ADMIN, OP_LOGON, L"", 0, 0, &d);
    ok(!AppxRegistered(CALLER_ADMIN, t1.fam), "V4: the logon function registered the removed package again\n");
    AppxDeploy(CALLER_STD2, OP_LOGON, L"", 0, 0, &d);
    ok(!AppxRegistered(CALLER_STD2, t1.fam), "V4: a user's logon registered the package the only holder removed\n");

    AppxDeploy(CALLER_ADMIN, OP_DEPROVISION, t1.fam, 0, 0, &d);
    purge(&t1);
out:
    AppxCleanup();
}
