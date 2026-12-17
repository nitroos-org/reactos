/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Staging a package through the deployment service: who may install what, the policy, the caller's file, the
 *              signature and the signer, the worker's refusals; the codes are those Windows 10 shows where they were
 *              measured, the others are ours
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Packages are made here (a stored zip, a block map with real hashes) and signed with throwaway certificates that are in
 * the machine's Root store while the test runs. A standard user is made, and logged on, for the rows that differ for it.
 */

#define COBJMACROS
#include <virtdisk.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <propsys.h>
#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <netfw.h>
#include <winsvc.h>
#include <sddl.h>
#include <aclapi.h>
#include <rpc.h>
#include <lm.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <wine/mssign.h>
#include "appxsvc_c.h"
#include "pkgbuild.h"
#include "manifesttie.h"
#include "appxproto.h"
#include "publisher.h"
#define APPX_REPORT_REGISTERED 1
#define APPX_REPORT_REMOVED 2

#define SIGNER_SUBJECT_FILE_VALUE 1

typedef HRESULT (WINAPI *PFN_SignerSign)(SIGNER_SUBJECT_INFO *, SIGNER_CERT *, SIGNER_SIGNATURE_INFO *,
                                         SIGNER_PROVIDER_INFO *, LPCWSTR, PCRYPT_ATTRIBUTES, void *);

#define HR_GENERIC          0x80073D19
#define HR_NOTIMPL          0x80004001
#define HR_ACCESS_DENIED    0x80070005

static PFN_SignerSign pSignerSign;
static WCHAR g_dir[MAX_PATH];
static WCHAR g_password[] = L"Appx-Stage-Test-2026!";

/* ---- certificates ---- */

struct signer
{
    WCHAR container[64];
    const CERT_CONTEXT *cert;
    HCERTSTORE store;
    BOOL in_root;
};

static BOOL make_signer(struct signer *s, PCWSTR subject, BOOL server_auth_only, BOOL trusted)
{
    CRYPT_KEY_PROV_INFO key_prov = { s->container, (LPWSTR)MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0, 0, NULL, AT_SIGNATURE };
    CRYPT_ALGORITHM_IDENTIFIER sig_alg = { (LPSTR)szOID_RSA_SHA256RSA, { 0, NULL } };
    CERT_NAME_BLOB name = { 0 };
    SYSTEMTIME start, end;
    HCRYPTPROV prov;
    HCRYPTKEY key = 0;
    CERT_EXTENSIONS extensions = { 0 };
    CERT_EXTENSION extension = { 0 };
    CERT_ENHKEY_USAGE usage;
    LPSTR usage_id = (LPSTR)szOID_PKIX_KP_SERVER_AUTH;
    BOOL ok_ = FALSE;
    static LONG counter;

    memset(s, 0, sizeof(*s));
    _snwprintf(s->container, _countof(s->container), L"AppxStageTest%08lx%ld", GetTickCount(), InterlockedIncrement(&counter));
    if (!CryptAcquireContextW(&prov, s->container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET)) return FALSE;
    if (!CryptGenKey(prov, AT_SIGNATURE, (2048 << 16), &key)) { CryptReleaseContext(prov, 0); return FALSE; }
    CryptDestroyKey(key);
    if (CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, NULL, &name.cbData, NULL) &&
        (name.pbData = HeapAlloc(GetProcessHeap(), 0, name.cbData)) &&
        CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, name.pbData, &name.cbData, NULL))
    {
        GetSystemTime(&start);
        end = start;
        end.wYear += 2;
        if (server_auth_only)
        {
            usage.cUsageIdentifier = 1;
            usage.rgpszUsageIdentifier = &usage_id;
            if (CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &usage, CRYPT_ENCODE_ALLOC_FLAG, NULL,
                                    &extension.Value.pbData, &extension.Value.cbData))
            {
                extension.pszObjId = (LPSTR)szOID_ENHANCED_KEY_USAGE;
                extensions.cExtension = 1;
                extensions.rgExtension = &extension;
            }
        }
        s->cert = CertCreateSelfSignCertificate(prov, &name, 0, &key_prov, &sig_alg, &start, &end, extensions.cExtension ? &extensions : NULL);
        if (extension.Value.pbData) LocalFree(extension.Value.pbData);
    }
    HeapFree(GetProcessHeap(), 0, name.pbData);
    CryptReleaseContext(prov, 0);
    if (!s->cert) return FALSE;
    s->store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    CertAddCertificateContextToStore(s->store, s->cert, CERT_STORE_ADD_ALWAYS, NULL);
    if (trusted)
    {
        HCERTSTORE root = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");

        if (root)
        {
            s->in_root = CertAddCertificateContextToStore(root, s->cert, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
            CertCloseStore(root, 0);
        }
        ok_ = s->in_root;
    }
    else
        ok_ = TRUE;
    return ok_;
}

static void remove_from_root(struct signer *s)
{
    HCERTSTORE root;
    PCCERT_CONTEXT found;

    if (!s->in_root) return;
    root = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");
    if (root)
    {
        found = CertFindCertificateInStore(root, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, s->cert, NULL);
        if (found) CertDeleteCertificateFromStore(found);
        CertCloseStore(root, 0);
    }
    s->in_root = FALSE;
}

static void free_signer(struct signer *s)
{
    HCRYPTPROV prov;

    remove_from_root(s);
    if (s->cert) CertFreeCertificateContext(s->cert);
    if (s->store) CertCloseStore(s->store, 0);
    CryptAcquireContextW(&prov, s->container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
}

static HRESULT sign_file(PCWSTR path, const struct signer *s)
{
    SIGNER_FILE_INFO file_info = { sizeof(file_info), path, NULL };
    DWORD index = 0;
    SIGNER_SUBJECT_INFO subject = { sizeof(subject), &index, SIGNER_SUBJECT_FILE_VALUE, { &file_info } };
    SIGNER_CERT_STORE_INFO store_info = { sizeof(store_info), s->cert, SIGNER_CERT_POLICY_CHAIN, s->store };
    SIGNER_CERT cert = { sizeof(cert), SIGNER_CERT_STORE, { (const WCHAR *)&store_info }, NULL };
    SIGNER_ATTR_AUTHCODE auth = { sizeof(auth), FALSE, FALSE, L"Appx stage test", NULL };
    SIGNER_SIGNATURE_INFO sig = { sizeof(sig), CALG_SHA_256, SIGNER_AUTHCODE_ATTR, { &auth }, NULL, NULL };

    cert.pCertStoreInfo = &store_info;
    return pSignerSign(&subject, &cert, &sig, NULL, NULL, NULL, NULL);
}

/* ---- packages ---- */

static const BYTE tool_exe[] = "MZ this is not a program";
static const BYTE *g_tool_data;         /* when set, the program of the package (instead of tool_exe) */
static DWORD g_tool_len;
static BYTE big[65536 * 2 + 5];

static const char *g_base_manifest;     /* when set, the manifest to start from (instead of pk_default_manifest) */
static const char *g_lie_mode;          /* when set, the package has the part lie/mode with this text (AppxLyingWorker) */
static DWORD g_wait_waits, g_wait_early, g_wait_early_ms;   /* the 20000-file row: how many waits, and how many returned a non-final state well before their 60 s */
static DWORD g_wait_final_ms;           /* when set, Run waits again (60 s at a time) until the state is final, for at most this long (the 20000-file row) */
static DWORD g_extra_files;             /* when set, the package has this many more one-byte files under many/ (AppxQuotaPost) */

/* Builds a package of the manifest with PUBLISHER, writes it as NAME in the test directory and signs it (SIGNER NULL:
 * not signed). FLAGS: 1 = a payload block that the block map does not describe; 8 = the zip holds app/Tool.exe and data/three.bin deflated; 2 = a zip entry "extra.old" and 4 = a zip entry "extra.txt"
 * that the block map does not list (the content types name txt only). */
static BOOL make_package(PCWSTR name, PCSTR publisher, PCSTR replace_from, PCSTR replace_to, DWORD flags,
                         const struct signer *signer, WCHAR *path)
{
    struct pk_part parts_[5], *parts = parts_;
    DWORD count = 3;
    char manifest[4096];
    char *p;
    DWORD size;
    BYTE *data;
    HANDLE file;
    BOOL ok_ = FALSE;

    memset(parts_, 0, sizeof(parts_));
    parts[0].zip_name = "app/Tool.exe"; parts[0].data = g_tool_data ? g_tool_data : tool_exe; parts[0].len = g_tool_data ? g_tool_len : sizeof(tool_exe); parts[0].map_name = "app\\Tool.exe";
    parts[1].zip_name = "Assets/Logo.png"; parts[1].data = (const BYTE *)"png"; parts[1].len = 3; parts[1].map_name = "Assets\\Logo.png";
    parts[2].zip_name = "data/three.bin"; parts[2].data = big; parts[2].len = sizeof(big); parts[2].map_name = "data\\three.bin";
    parts[2].tamper = flags & 1;
    parts[2].deflate = (flags & 8) != 0;
    parts[0].deflate = (flags & 8) != 0;
    if (flags & 6)
    {
        parts[3].zip_name = (flags & 2) ? "extra.old" : "extra.txt"; parts[3].data = (const BYTE *)"xyz"; parts[3].len = 3; parts[3].map_name = NULL;
        count = 4;
        pk_content_types = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                           "<Default Extension=\"txt\" ContentType=\"text/plain\"/><Default Extension=\"exe\" ContentType=\"application/x-msdownload\"/></Types>";
    }
    else if (g_lie_mode)
    {
        parts[3].zip_name = "lie/mode"; parts[3].data = (const BYTE *)g_lie_mode; parts[3].len = (DWORD)strlen(g_lie_mode); parts[3].map_name = "lie\\mode";
        count = 4;
    }
    if (g_extra_files)
    {
        DWORD n;
        char (*names)[24], (*maps)[28];

        /* the names stay allocated until the process ends: a test program */
        parts = calloc(count + g_extra_files, sizeof(*parts));
        names = calloc(g_extra_files, sizeof(*names));
        maps = calloc(g_extra_files, sizeof(*maps));
        memcpy(parts, parts_, count * sizeof(*parts));
        for (n = 0; n < g_extra_files; n++)
        {
            sprintf(names[n], "many/%07lu.t", n);
            sprintf(maps[n], "many\\%07lu.t", n);
            parts[count + n].zip_name = names[n];
            parts[count + n].data = (const BYTE *)"x";
            parts[count + n].len = 1;
            parts[count + n].map_name = maps[n];
        }
        count += g_extra_files;
        pk_content_types = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                           "<Default Extension=\"t\" ContentType=\"text/plain\"/><Default Extension=\"exe\" ContentType=\"application/x-msdownload\"/></Types>";
    }
    strcpy(manifest, g_base_manifest ? g_base_manifest : pk_default_manifest);
    p = strstr(manifest, "CN=Test");
    if (p)
    {
        memmove(p + strlen(publisher), p + 7, strlen(p + 7) + 1);
        memcpy(p, publisher, strlen(publisher));
    }
    if (replace_from && (p = strstr(manifest, replace_from)))
    {
        memmove(p + strlen(replace_to), p + strlen(replace_from), strlen(p + strlen(replace_from)) + 1);
        memcpy(p, replace_to, strlen(replace_to));
    }
    data = pk_build(parts, count, manifest, &size);
    pk_content_types = NULL;
    _snwprintf(path, MAX_PATH, L"%ls\\%ls", g_dir, name);
    path[MAX_PATH - 1] = 0;
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD written;

        ok_ = WriteFile(file, data, size, &written, NULL) && written == size;
        CloseHandle(file);
    }
    free(data);
    if (ok_ && signer)
    {
        HRESULT hr = sign_file(path, signer);

        ok(hr == S_OK, "SignerSign(%ls): %lx\n", name, hr);
        ok_ = hr == S_OK;
    }
    return ok_;
}

/* changes the second byte of the first TEXT in the file (a stored part of the zip) */
/* the signature check's answer for a damaged package (ours; VERIFY ON ORACLE: the row asserts the refusal before the parse and the empty root, not this code) */
#define MANIFEST_CHANGED_EXTENDED 0x800B0003
static BOOL ChangeStoredText(PCWSTR Path, const char *Text)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD Size, Got, At;
    BYTE *Data;
    BOOL Done = FALSE;

    if (File == INVALID_HANDLE_VALUE) return FALSE;
    Size = GetFileSize(File, NULL);
    Data = malloc(Size);
    if (Data && ReadFile(File, Data, Size, &Got, NULL) && Got == Size)
    {
        for (At = 0; At + strlen(Text) <= Size && !Done; At++)
        {
            if (memcmp(Data + At, Text, strlen(Text))) continue;
            Data[At + 1] ^= 0x20;
            SetFilePointer(File, At + 1, NULL, FILE_BEGIN);
            Done = WriteFile(File, Data + At + 1, 1, &Got, NULL);
        }
    }
    free(Data);
    CloseHandle(File);
    return Done;
}

/* ---- the service ---- */

static handle_t Bind(void)
{
    RPC_WSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"appxsvc", NULL, &String) != RPC_S_OK) return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK) Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

struct result
{
    DWORD begin, state, error, extended;
};

/* a wait of the 20000-file row that came back with a state that is not final after much less than its 60 s is the service ending the wait early (not load) */
static void NoteWait(DWORD Took, DWORD State)
{
    g_wait_waits++;
    if ((State == APPXSVC_STATE_QUEUED || State == APPXSVC_STATE_PROCESSING) && Took < 55000)
    {
        g_wait_early++;
        g_wait_early_ms = Took;
    }
}

/* Add (or another kind) of TARGET by the caller whose impersonation token is TOKEN (NULL: this process) */
static void Run(HANDLE Token, DWORD Kind, PCWSTR Target, struct result *R)
{
    handle_t Binding;
    APPXSVC_REQUEST Request = { Kind, 0, (WCHAR *)Target };
    APPXSVC_STATUS Status = { 0 };
    GUID Id;
    DWORD Extended = 0, WaitAt;

    memset(R, 0, sizeof(*R));
    if (Token) SetThreadToken(NULL, Token);
    Binding = Bind();
    if (!Binding) { R->begin = 0xB1D00001; goto Done; }
    RpcTryExcept
    {
        R->begin = AppxBegin(Binding, &Request, &Id, &Extended);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        R->begin = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    if (R->begin) { R->extended = Extended; goto Done; }
    Binding = Bind();
    if (!Binding) { R->begin = 0xB1D00002; goto Done; }
    WaitAt = GetTickCount();
    RpcTryExcept
    {
        R->begin = AppxWait(Binding, &Id, 60000, &Status);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        R->begin = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    if (g_wait_final_ms && !R->begin) NoteWait(GetTickCount() - WaitAt, Status.State);
    if (g_wait_final_ms && !R->begin)
    {
        DWORD Begun = GetTickCount();

        while (Status.State == APPXSVC_STATE_QUEUED || Status.State == APPXSVC_STATE_PROCESSING)
        {
            if (GetTickCount() - Begun >= g_wait_final_ms) break;
            Binding = Bind();
            if (!Binding) { R->begin = 0xB1D00002; goto Done; }
            WaitAt = GetTickCount();
            RpcTryExcept
            {
                R->begin = AppxWait(Binding, &Id, 60000, &Status);
            }
            RpcExcept(EXCEPTION_EXECUTE_HANDLER)
            {
                R->begin = RpcExceptionCode();
            }
            RpcEndExcept
            RpcBindingFree(&Binding);
            if (R->begin) break;
            NoteWait(GetTickCount() - WaitAt, Status.State);
        }
    }
    R->state = Status.State;
    R->error = Status.ErrorCode;
    R->extended = Status.ExtendedCode;
Done:
    if (Token) RevertToSelf();
}

static BOOL StartIt(SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    DWORD i;

    if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) return FALSE;
    for (i = 0; i < 300; i++)
    {
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_RUNNING) return TRUE;
        Sleep(100);
    }
    return FALSE;
}

/* the package families that these programs stage themselves (AppxStage, AppxUpgrade, AppxQuotaPost, AppxLyingWorker): a package of any other family
 * (a real one installed on the machine) is not theirs. They count, find, remove and look up the keys of THESE families only: a test must not
 * remove what it did not install. The prefix is the start of the package's full name (<Name>_<version>_<arch>__<publisher id>); the publisher
 * ids of the rows differ (the test signer, an extended-validation shaped subject, "Somebody else"), the names do not. */
static const struct { PCWSTR Prefix; PCSTR Rows; } g_OwnFamilies[] =
{
    { L"Test.App_",     "the default name: the add, remove, key, activation, upgrade, publisher, dependency and lying-worker rows" },
    { L"Test.Sweep_",   "the sweep row" },
    { L"Test.Keyless_", "the row of a package without a key" },
    { L"Test.Fa",       "the F rows: Test.Fa00 .. Test.Fa17" },
    { L"Test.Time",     "the T rows: Test.Time00 .., Test.TimeB, Test.TimeC" },
    { L"Test.Hd_",      "the H rows" },
    { L"Test.Up",       "the U rows: Test.Up1, Test.Up2" },
    { L"Test.Run1_",    "the W row" },
    { L"Test.Held",     "the handle rows: Test.Held1, Test.Held2" },
    { L"Test.Many",     "the 20000-file row: Test.Many20000" },
};

static BOOL IsOwnName(PCWSTR Name)
{
    DWORD i;

    for (i = 0; i < ARRAYSIZE(g_OwnFamilies); i++)
        if (!_wcsnicmp(Name, g_OwnFamilies[i].Prefix, wcslen(g_OwnFamilies[i].Prefix))) return TRUE;
    return FALSE;
}

/* counts what is in a directory of the package root (the administrators may list it): the staging directory, or the root itself
 * (without the staging directory) */
static DWORD CountIn(BOOL Staging)
{
    WCHAR Path[MAX_PATH], Root[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Handle;
    DWORD Count = 0, Length = GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH);

    if (!Length) wcscpy(Root, L"C:\\Program Files");
    _snwprintf(Path, MAX_PATH, L"%ls\\WindowsApps%ls\\*", Root, Staging ? L"\\.nitro-staging" : L"");
    Handle = FindFirstFileW(Path, &Find);
    if (Handle == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 0 : 0xFFFF;
    do
    {
        if (wcscmp(Find.cFileName, L".") && wcscmp(Find.cFileName, L"..") && (Staging || (wcscmp(Find.cFileName, L".nitro-staging") && IsOwnName(Find.cFileName)))) Count++;
    } while (FindNextFileW(Handle, &Find));
    FindClose(Handle);
    return Count;
}

/* the name of the first directory of the package root that is one of this test's own packages (a staged package's full name) */
static BOOL FirstRootEntry(PWSTR Name, DWORD Count)
{
    WCHAR Path[MAX_PATH], Root[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Handle;
    BOOL Found = FALSE;

    if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
    _snwprintf(Path, MAX_PATH, L"%ls\\WindowsApps\\*", Root);
    Handle = FindFirstFileW(Path, &Find);
    if (Handle == INVALID_HANDLE_VALUE) return FALSE;
    do
    {
        if (wcscmp(Find.cFileName, L".") && wcscmp(Find.cFileName, L"..") && wcscmp(Find.cFileName, L".nitro-staging") && IsOwnName(Find.cFileName) && !Found)
        {
            wcsncpy(Name, Find.cFileName, Count);
            Name[Count - 1] = 0;
            Found = TRUE;
        }
    } while (FindNextFileW(Handle, &Find));
    FindClose(Handle);
    return Found;
}

static DWORD StagingCount(void) { return CountIn(TRUE); }
static DWORD RootCount(void) { return CountIn(FALSE); }

/* the caller's own keys and the report (decision E, E1): the key is State 4 after an Add; a report changes only that key and a wrong one is ignored */
static DWORD KeyAt(HANDLE Token, DWORD Index, APPXSVC_KEY *Key)
{
    handle_t Binding;
    DWORD Error;

    memset(Key, 0, sizeof(*Key));
    if (Token) SetThreadToken(NULL, Token);
    Binding = Bind();
    if (!Binding) { if (Token) RevertToSelf(); return 0xB1D00001; }
    RpcTryExcept
    {
        Error = AppxKey(Binding, Index, Key);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    if (Token) RevertToSelf();
    return Error;
}

/* the caller's key of the package FULL (its own, whatever other keys the caller has), or ERROR_NO_MORE_ITEMS */
static DWORD KeyNamed(HANDLE Token, PCWSTR Full, APPXSVC_KEY *Key)
{
    DWORD i, Error;

    for (i = 0; i < 64; i++)
    {
        Error = KeyAt(Token, i, Key);
        if (Error != ERROR_SUCCESS) return Error;
        if (!_wcsicmp(Key->FullName, Full)) return ERROR_SUCCESS;
    }
    memset(Key, 0, sizeof(*Key));
    return ERROR_NO_MORE_ITEMS;
}

/* how many keys of this test's own families the caller has */
static DWORD OwnKeyCount(HANDLE Token)
{
    APPXSVC_KEY Key;
    DWORD i, Count = 0;

    for (i = 0; i < 64 && KeyAt(Token, i, &Key) == ERROR_SUCCESS; i++)
        if (IsOwnName(Key.FullName)) Count++;
    return Count;
}

static DWORD ReportAs(HANDLE Token, PCWSTR Full, DWORD Outcome)
{
    handle_t Binding;
    DWORD Error;
    WCHAR Name[300];

    lstrcpynW(Name, Full, 300);
    if (Token) SetThreadToken(NULL, Token);
    Binding = Bind();
    if (!Binding) { if (Token) RevertToSelf(); return 0xB1D00001; }
    RpcTryExcept
    {
        Error = AppxReport(Binding, Name, Outcome);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    if (Token) RevertToSelf();
    return Error;
}

static void KeyRows(const char *What, HANDLE Token, PCWSTR Full)
{
    APPXSVC_KEY Key;
    DWORD Error = KeyNamed(Token, Full, &Key);

    ok(Error == ERROR_SUCCESS && Key.State == 4 && !wcscmp(Key.FullName, Full), "%s: own key: %lu state %lu name %ls (expected State 4, the package)\n", What, Error, Key.State, Key.FullName);
    ok(OwnKeyCount(Token) == 1, "%s: %lu keys of the test's own packages, expected one\n", What, OwnKeyCount(Token));
    ok(ReportAs(Token, Full, 99) == ERROR_INVALID_PARAMETER, "%s: an unknown outcome\n", What);
    ok(ReportAs(Token, L"Nobody.Else_1.0.0.0_x64__0000000000000", APPX_REPORT_REGISTERED) == ERROR_SUCCESS, "%s: a report for a package without a key\n", What);
    ok(OwnKeyCount(Token) == 1, "%s: that report made a key (%lu keys of the test's own packages)\n", What, OwnKeyCount(Token));
    ok(ReportAs(Token, Full, APPX_REPORT_REMOVED) == ERROR_SUCCESS, "%s: a REMOVED report for a pending registration\n", What);
    ok(KeyNamed(Token, Full, &Key) == ERROR_SUCCESS && Key.State == 4, "%s: a REMOVED report changed a registration that is pending (State %lu)\n", What, Key.State);
    ok(ReportAs(Token, Full, APPX_REPORT_REGISTERED) == ERROR_SUCCESS, "%s: the report\n", What);
    ok(KeyNamed(Token, Full, &Key) == ERROR_SUCCESS && Key.State == 1, "%s: the report did not clear the pending flag (State %lu)\n", What, Key.State);
    ok(ReportAs(Token, Full, APPX_REPORT_REMOVED) == ERROR_SUCCESS, "%s: a REMOVED report for a holder\n", What);
    ok(KeyNamed(Token, Full, &Key) == ERROR_SUCCESS && Key.State == 1, "%s: a false REMOVED report changed a registered key (State %lu)\n", What, Key.State);
}

/* an Add that completed: the package is staged and the caller has a key (user side pending); the same caller's Remove takes both away */
static void ExpectAdded(const char *What, HANDLE Token, const struct result *R)
{
    WCHAR Full[MAX_PATH];
    struct result Gone;

    ok(R->begin == 0 && R->state == APPXSVC_STATE_COMPLETED, "%s: begin %lx state %lu error %lu extended %lx\n", What, R->begin, R->state, R->error, R->extended);
    ok(StagingCount() == 0, "%s: %lu items are left in the staging directory\n", What, StagingCount());
    ok(RootCount() == 1, "%s: %lu items are in the package root, expected the package\n", What, RootCount());
    if (FirstRootEntry(Full, MAX_PATH))
    {
        KeyRows(What, Token, Full);
        Run(Token, APPXSVC_OP_REMOVE, Full, &Gone);
        ok(Gone.begin == 0 && Gone.state == APPXSVC_STATE_COMPLETED, "%s: remove: begin %lx state %lu error %lu extended %lx\n", What, Gone.begin, Gone.state, Gone.error, Gone.extended);
    }
    ok(RootCount() == 0, "%s: %lu items are still in the package root after the caller's Remove\n", What, RootCount());
}

static void Expect(const char *What, const struct result *R, DWORD Error, DWORD Extended)
{
    ok(R->begin == 0, "%s: Begin/Wait failed: %lx\n", What, R->begin);
    ok(R->state == APPXSVC_STATE_ERROR, "%s: state %lu\n", What, R->state);
    if (Error) ok(R->error == Error, "%s: error %lu, expected %lu\n", What, R->error, Error);
    ok(R->extended == Extended, "%s: extended %lx, expected %lx\n", What, R->extended, Extended);
    ok(StagingCount() == 0, "%s: %lu items are left in the staging directory\n", What, StagingCount());
    ok(RootCount() == 0, "%s: %lu items are in the package root (nothing is registered, so nothing may stay)\n", What, RootCount());
}

static HANDLE LogonStandardUser(PWSTR Name, DWORD NameLength)
{
    USER_INFO_1 Info;
    NET_API_STATUS Status = NERR_UserExists;
    DWORD Err, Try;
    HANDLE Token = NULL;

    for (Try = 0; Try < 5 && Status == NERR_UserExists; Try++)
    {
        _snwprintf(Name, NameLength, L"appxstd%lx", (GetTickCount() + Try * 7919) & 0xffffff);
        memset(&Info, 0, sizeof(Info));
        Info.usri1_name = Name;
        Info.usri1_password = g_password;
        Info.usri1_priv = USER_PRIV_USER;
        Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
        Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Err);
    }
    if (Status != NERR_Success) return NULL;
    if (!LogonUserW(Name, L".", g_password, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        NetUserDel(NULL, Name);
        return NULL;
    }
    return Token;
}

static void SetPolicy(PCWSTR Name, DWORD Value, BOOL Delete)
{
    HKEY Key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Policies\\Microsoft\\Windows\\Appx", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) != ERROR_SUCCESS)
        return;
    if (Delete) RegDeleteValueW(Key, Name);
    else RegSetValueExW(Key, Name, 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
    RegCloseKey(Key);
}


/* the DACL of a file, protected, from SDDL */
static BOOL ProtectFile(PCWSTR File, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    BOOL Present, Defaulted, Ok;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL)) return FALSE;
    Ok = GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) &&
         SetNamedSecurityInfoW((PWSTR)File, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, Dacl, NULL) == ERROR_SUCCESS;
    LocalFree(Sd);
    return Ok;
}

/* the mandatory label of a file from SDDL ("S:(ML;;NR;;;HI)") */
static DWORD LabelFile(PCWSTR File, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Sd;
    PACL Sacl;
    BOOL Present, Defaulted;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL)) return GetLastError();
    if (!GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted)) { Error = GetLastError(); LocalFree(Sd); return Error; }
    Error = SetNamedSecurityInfoW((PWSTR)File, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, Sacl);
    LocalFree(Sd);
    return Error;
}

/* the token of this process at an integrity level, as an impersonation token a call can be made with */
static HANDLE ImpersonationAt(DWORD Rid, BOOL DenyAdministrators)
{
    SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY }, Nt = { SECURITY_NT_AUTHORITY };
    HANDLE Self, Filtered = NULL, Imp = NULL;
    PSID Sid = NULL, Admins = NULL;
    SID_AND_ATTRIBUTES Disable;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Self)) return NULL;
    if (DenyAdministrators)
    {
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);
        Disable.Sid = Admins;
        Disable.Attributes = 0;
        if (!CreateRestrictedToken(Self, 0, 1, &Disable, 0, NULL, 0, NULL, &Filtered)) Filtered = NULL;
        FreeSid(Admins);
        CloseHandle(Self);
        Self = Filtered;
        if (!Self) return NULL;
    }
    if (DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp) && Rid)
    {
        TOKEN_MANDATORY_LABEL Mandatory;

        AllocateAndInitializeSid(&Label, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &Sid);
        Mandatory.Label.Sid = Sid;
        Mandatory.Label.Attributes = SE_GROUP_INTEGRITY;
        if (!SetTokenInformation(Imp, TokenIntegrityLevel, &Mandatory, sizeof(Mandatory))) { CloseHandle(Imp); Imp = NULL; }
        FreeSid(Sid);
    }
    CloseHandle(Self);
    return Imp;
}


/* ---- sources on other volumes: a virtual CD-ROM (the drive belongs to the user who mounted it) and a FAT volume ---- */

#define ISO_SECTOR 2048
#define ISO_PT_L 18
#define ISO_PT_M 19
#define ISO_ROOT 20
#define ISO_FILE 21
#define ISO_NAME "GOOD.MSX"

static void IsoPut733(BYTE *p, DWORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24);
    p[4] = (BYTE)(v >> 24); p[5] = (BYTE)(v >> 16); p[6] = (BYTE)(v >> 8); p[7] = (BYTE)v;
}

static void IsoPut723(BYTE *p, WORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v;
}

static DWORD IsoRecord(BYTE *p, DWORD Lba, DWORD Size, BYTE Flags, const char *Name, DWORD NameLen)
{
    DWORD Len = 33 + NameLen;

    if (Len & 1) Len++;
    memset(p, 0, Len);
    p[0] = (BYTE)Len;
    IsoPut733(p + 2, Lba);
    IsoPut733(p + 10, Size);
    p[18] = 126; p[19] = 1; p[20] = 1;
    p[25] = Flags;
    IsoPut723(p + 28, 1);
    p[32] = (BYTE)NameLen;
    memcpy(p + 33, Name, NameLen);
    return Len;
}

/* an ISO 9660 level 1 image with the one file ISO_NAME holding DATA */
static BYTE *BuildIso(const BYTE *Data, DWORD Length, DWORD *Size)
{
    DWORD Sectors = ISO_FILE + (Length + ISO_SECTOR - 1) / ISO_SECTOR + 2, i, Off;
    BYTE *Iso = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Sectors * ISO_SECTOR), *Pvd, *Dir, *Pt;

    if (!Iso) return NULL;
    Pvd = Iso + 16 * ISO_SECTOR;
    Pvd[0] = 1; memcpy(Pvd + 1, "CD001", 5); Pvd[6] = 1;
    memset(Pvd + 8, ' ', 64);
    memcpy(Pvd + 40, "APPXTEST", 8);
    IsoPut733(Pvd + 80, Sectors);
    IsoPut723(Pvd + 120, 1);
    IsoPut723(Pvd + 124, 1);
    IsoPut723(Pvd + 128, ISO_SECTOR);
    IsoPut733(Pvd + 132, 10);
    *(DWORD *)(Pvd + 140) = ISO_PT_L;
    Pvd[148] = 0; Pvd[149] = 0; Pvd[150] = 0; Pvd[151] = ISO_PT_M;
    IsoRecord(Pvd + 156, ISO_ROOT, ISO_SECTOR, 2, "\0", 1);
    Pvd[156] = 34;
    memset(Pvd + 190, ' ', 813 - 190);
    for (i = 0; i < 4; i++) memset(Pvd + 813 + i * 17, '0', 16);
    memcpy(Pvd + 813, "2026010100000000", 16);
    memcpy(Pvd + 830, "2026010100000000", 16);
    Pvd[881] = 1;
    Iso[17 * ISO_SECTOR] = 255; memcpy(Iso + 17 * ISO_SECTOR + 1, "CD001", 5); Iso[17 * ISO_SECTOR + 6] = 1;
    Pt = Iso + ISO_PT_L * ISO_SECTOR;
    Pt[0] = 1; *(DWORD *)(Pt + 2) = ISO_ROOT; Pt[6] = 1; Pt[7] = 0;
    Pt = Iso + ISO_PT_M * ISO_SECTOR;
    Pt[0] = 1; Pt[2] = 0; Pt[3] = 0; Pt[4] = 0; Pt[5] = ISO_ROOT; Pt[6] = 0; Pt[7] = 1;
    Dir = Iso + ISO_ROOT * ISO_SECTOR;
    Off = IsoRecord(Dir, ISO_ROOT, ISO_SECTOR, 2, "\0", 1);
    Off += IsoRecord(Dir + Off, ISO_ROOT, ISO_SECTOR, 2, "\1", 1);
    IsoRecord(Dir + Off, ISO_FILE, Length, 0, ISO_NAME ";1", sizeof(ISO_NAME ";1") - 1);
    memcpy(Iso + ISO_FILE * ISO_SECTOR, Data, Length);
    *Size = Sectors * ISO_SECTOR;
    return Iso;
}

/* the package PATH as an image, mounted as a virtual CD-ROM for the caller (the drive then belongs to the caller; SD, if given, is the
 * descriptor of the drive); the drive letter, 0 if it cannot be done */
static WCHAR MountPackage(PCWSTR Package, PSECURITY_DESCRIPTOR Sd, HANDLE *Disk, WCHAR *Image)
{
    static const GUID Microsoft = { 0xEC984AEC, 0xA0F9, 0x47e9, { 0x90, 0x1F, 0x71, 0x41, 0x5A, 0x66, 0x34, 0x5B } };
    VIRTUAL_STORAGE_TYPE Type;
    WCHAR Physical[16], Dir[MAX_PATH];
    ULONG Bytes = sizeof(Physical);
    DWORD Size, Read, Written;
    BYTE *Data = NULL, *Iso;
    HANDLE File;

    *Disk = NULL;
    File = CreateFileW(Package, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) return 0;
    Size = GetFileSize(File, NULL);
    Data = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Data || !ReadFile(File, Data, Size, &Read, NULL) || Read != Size) { CloseHandle(File); HeapFree(GetProcessHeap(), 0, Data); return 0; }
    CloseHandle(File);
    Iso = BuildIso(Data, Size, &Size);
    HeapFree(GetProcessHeap(), 0, Data);
    if (!Iso) return 0;
    GetTempPathW(MAX_PATH, Dir);
    if (!GetTempFileNameW(Dir, L"axi", 0, Image)) { HeapFree(GetProcessHeap(), 0, Iso); return 0; }
    File = CreateFileW(Image, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE || !WriteFile(File, Iso, Size, &Written, NULL) || Written != Size)
    {
        if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
        HeapFree(GetProcessHeap(), 0, Iso);
        return 0;
    }
    CloseHandle(File);
    HeapFree(GetProcessHeap(), 0, Iso);
    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    Type.VendorId = Microsoft;
    if (OpenVirtualDisk(&Type, Image, VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO | VIRTUAL_DISK_ACCESS_DETACH,
                        OPEN_VIRTUAL_DISK_FLAG_NONE, NULL, Disk) != ERROR_SUCCESS)
        return 0;
    if (AttachVirtualDisk(*Disk, Sd, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME, 0, NULL, NULL) != ERROR_SUCCESS ||
        GetVirtualDiskPhysicalPath(*Disk, &Bytes, Physical) != ERROR_SUCCESS)
    {
        CloseHandle(*Disk);
        *Disk = NULL;
        return 0;
    }
    return Physical[4];
}

static void UnmountPackage(HANDLE Disk, PCWSTR Image)
{
    if (Disk)
    {
        DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        CloseHandle(Disk);
    }
    DeleteFileW(Image);
}

/* the first fixed or removable volume with a FAT file system, 0 if the machine has none */
static WCHAR FatDrive(void)
{
    DWORD Drives = GetLogicalDrives(), i;

    for (i = 2; i < 26; i++)
    {
        WCHAR Root[4] = { (WCHAR)(L'A' + i), L':', L'\\', 0 }, Fs[32];
        UINT Type;

        if (!(Drives & (1 << i))) continue;
        Type = GetDriveTypeW(Root);
        if ((Type == DRIVE_FIXED || Type == DRIVE_REMOVABLE) && GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, Fs, _countof(Fs)) && !_wcsnicmp(Fs, L"FAT", 3))
            return Root[0];
    }
    return 0;
}

/* a junction: DIR (empty, existing) becomes a mount point that leads to TARGET (an NT path) */
static BOOL MakeJunction(PCWSTR Dir, PCWSTR Target)
{
    struct
    {
        DWORD Tag;
        WORD DataLength, Reserved, SubstituteOffset, SubstituteLength, PrintOffset, PrintLength;
        WCHAR Path[MAX_PATH];
    } Reparse;
    HANDLE Handle = CreateFileW(Dir, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    WORD Length = (WORD)(wcslen(Target) * sizeof(WCHAR));
    DWORD Bytes;
    BOOL Done;

    if (Handle == INVALID_HANDLE_VALUE) return FALSE;
    memset(&Reparse, 0, sizeof(Reparse));
    Reparse.Tag = 0xA0000003;           /* IO_REPARSE_TAG_MOUNT_POINT */
    Reparse.SubstituteLength = Length;
    memcpy(Reparse.Path, Target, Length);
    Reparse.PrintOffset = Length + sizeof(WCHAR);
    Reparse.DataLength = 8 + Length + 2 * sizeof(WCHAR);
    Done = DeviceIoControl(Handle, 0x900A4 /* FSCTL_SET_REPARSE_POINT */, &Reparse, 8 + Reparse.DataLength, NULL, 0, &Bytes, NULL);
    CloseHandle(Handle);
    return Done;
}

/* a pipe server that records what it was given: the impersonation level of the client that opened it (-1: nobody came or no impersonation) */
struct pipe_spy
{
    HANDLE pipe, stop, thread;
    LONG level;
    BOOL connected;
};

static DWORD WINAPI PipeSpy(void *Context)
{
    struct pipe_spy *Spy = Context;
    OVERLAPPED Ov;
    HANDLE Wait[2];
    DWORD Got;

    memset(&Ov, 0, sizeof(Ov));
    Ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ConnectNamedPipe(Spy->pipe, &Ov) && GetLastError() == ERROR_IO_PENDING)
    {
        Wait[0] = Ov.hEvent;
        Wait[1] = Spy->stop;
        if (WaitForMultipleObjects(2, Wait, FALSE, INFINITE) != WAIT_OBJECT_0)
        {
            CancelIo(Spy->pipe);
            CloseHandle(Ov.hEvent);
            return 0;
        }
        GetOverlappedResult(Spy->pipe, &Ov, &Got, FALSE);
        Spy->connected = TRUE;
    }
    else Spy->connected = GetLastError() == ERROR_PIPE_CONNECTED;
    if (Spy->connected && ImpersonateNamedPipeClient(Spy->pipe))
    {
        HANDLE Token = NULL;
        SECURITY_IMPERSONATION_LEVEL Level;
        DWORD Length;

        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) &&
            GetTokenInformation(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Length))
            Spy->level = (LONG)Level;
        if (Token) CloseHandle(Token);
        RevertToSelf();
    }
    if (Spy->connected) DisconnectNamedPipe(Spy->pipe);
    CloseHandle(Ov.hEvent);
    return 0;
}

static BOOL SpyStart(struct pipe_spy *Spy, PCWSTR Name)
{
    DWORD Id;

    memset(Spy, 0, sizeof(*Spy));
    Spy->level = -1;
    Spy->pipe = CreateNamedPipeW(Name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, NULL);
    if (Spy->pipe == INVALID_HANDLE_VALUE) return FALSE;
    Spy->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    Spy->thread = CreateThread(NULL, 0, PipeSpy, Spy, 0, &Id);
    return Spy->thread != NULL;
}

static void SpyStop(struct pipe_spy *Spy)
{
    SetEvent(Spy->stop);
    WaitForSingleObject(Spy->thread, 5000);
    CloseHandle(Spy->thread);
    CloseHandle(Spy->stop);
    CloseHandle(Spy->pipe);
}

/* ---- the signed manifest, and packages with a service (review 3c M2, manifest_verified) ---- */

static void ReplaceOnce(char *Text, const char *From, const char *To)
{
    char *At = strstr(Text, From);

    if (!At) return;
    memmove(At + strlen(To), At + strlen(From), strlen(At + strlen(From)) + 1);
    memcpy(At, To, strlen(To));
}

#define NS_DESKTOP6 "xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\" "
#define NS_DESKTOP2 "xmlns:desktop2=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2\" "

/* a package whose application declares the packaged service NAME under ACCOUNT ("localService" or "localSystem"), and with RULES a firewall rule */
static BOOL make_service_package(PCWSTR File, PCSTR Name, PCSTR Account, BOOL Rules, const struct signer *Signer, WCHAR *Path)
{
    static char Manifest[4096];
    char Ext[1024], Caps[256], PkgExt[512];
    BOOL System = !strcmp(Account, "localSystem"), Ok;

    strcpy(Manifest, pk_default_manifest);
    ReplaceOnce(Manifest, "IgnorableNamespaces=\"uap rescap\"", NS_DESKTOP6 NS_DESKTOP2 "IgnorableNamespaces=\"uap rescap desktop6 desktop2\"");
    sprintf(Caps, "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/>%s",
            System ? "<rescap:Capability Name=\"localSystemServices\"/>" : "");
    ReplaceOnce(Manifest, "<rescap:Capability Name=\"runFullTrust\"/>", Caps);
    sprintf(Ext, "<Extensions><desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
            "<desktop6:Service Name=\"%s\" StartupType=\"manual\" StartAccount=\"%s\"/></desktop6:Extension></Extensions></Application></Applications>", Name, Account);
    PkgExt[0] = 0;
    if (Rules)
        strcpy(PkgExt, "<Extensions><desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app\\Tool.exe\">"
               "<desktop2:Rule Direction=\"out\" IPProtocol=\"TCP\" Profile=\"all\"/></desktop2:FirewallRules></desktop2:Extension></Extensions>");
    strcat(Ext, PkgExt);
    ReplaceOnce(Manifest, "</Application></Applications>", Ext);
    g_base_manifest = Manifest;
    Ok = make_package(File, "CN=Appx stage test signer", NULL, NULL, 0, Signer, Path);
    g_base_manifest = NULL;
    return Ok;
}

static BOOL ServiceConfig(PCWSTR Name, PWSTR Image, DWORD Units, DWORD *Start, PWSTR Account, DWORD AccountUnits)
{
    SC_HANDLE Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), S;
    QUERY_SERVICE_CONFIGW *Config;
    DWORD Need = 0;
    BOOL Ok = FALSE;

    if (!Scm) return FALSE;
    S = OpenServiceW(Scm, Name, SERVICE_QUERY_CONFIG);
    if (S)
    {
        QueryServiceConfigW(S, NULL, 0, &Need);
        Config = Need ? HeapAlloc(GetProcessHeap(), 0, Need) : NULL;
        if (Config && QueryServiceConfigW(S, Config, Need, &Need))
        {
            wcsncpy(Image, Config->lpBinaryPathName, Units - 1); Image[Units - 1] = 0;
            *Start = Config->dwStartType;
            wcsncpy(Account, Config->lpServiceStartName ? Config->lpServiceStartName : L"", AccountUnits - 1); Account[AccountUnits - 1] = 0;
            Ok = TRUE;
        }
        HeapFree(GetProcessHeap(), 0, Config);
        CloseServiceHandle(S);
    }
    CloseServiceHandle(Scm);
    return Ok;
}

static void DropService(PCWSTR Name)
{
    SC_HANDLE Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS), S;

    if (!Scm) return;
    S = OpenServiceW(Scm, Name, DELETE);
    if (S) { DeleteService(S); CloseServiceHandle(S); }
    CloseServiceHandle(Scm);
}

/* An elevated administrator's Add of a package with a packaged service (and rules) completes: the service exists, Manual, with the declared
 * account and its image inside the package folder; the package's Remove takes it away. */
static void ExpectServiceAdded(const char *What, PCWSTR Service, PCWSTR Account, const struct result *R)
{
    WCHAR Full[MAX_PATH], Image[MAX_PATH * 2], Expected[MAX_PATH * 2], Root[MAX_PATH], Name[100];
    DWORD Start = 0;
    struct result Gone;

    ok(R->begin == 0 && R->state == APPXSVC_STATE_COMPLETED, "%s: begin %lx state %lu error %lu extended %lx\n", What, R->begin, R->state, R->error, R->extended);
    ok(StagingCount() == 0, "%s: %lu items are left in the staging directory\n", What, StagingCount());
    ok(RootCount() == 1, "%s: %lu items are in the package root, expected the package\n", What, RootCount());
    if (!FirstRootEntry(Full, MAX_PATH)) { DropService(Service); return; }
    if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
    if (ServiceConfig(Service, Image, _countof(Image), &Start, Name, _countof(Name)))
    {
        _snwprintf(Expected, _countof(Expected), L"\"%ls\\WindowsApps\\%ls\\app\\Tool.exe\"", Root, Full);
        ok(!_wcsicmp(Image, Expected), "%s: image path %ls, expected %ls\n", What, Image, Expected);
        ok(Start == SERVICE_DEMAND_START, "%s: start type %lu, expected Manual\n", What, Start);
        ok(!_wcsicmp(Name, Account), "%s: account %ls, expected %ls\n", What, Name, Account);
    }
    else ok(0, "%s: the service %ls does not exist (%lu)\n", What, Service, GetLastError());
    Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
    ok(Gone.begin == 0 && Gone.state == APPXSVC_STATE_COMPLETED, "%s: remove: begin %lx state %lu error %lu extended %lx\n", What, Gone.begin, Gone.state, Gone.error, Gone.extended);
    ok(RootCount() == 0, "%s: %lu items are still in the package root after the Remove\n", What, RootCount());
    ok(!ServiceConfig(Service, Image, _countof(Image), &Start, Name, _countof(Name)), "%s: the service stayed after the Remove\n", What);
    DropService(Service);
}

static void ServiceRows(const struct signer *Good, HANDLE StdToken, PWSTR Path)
{
    struct result R;

    DropService(L"Orm5StageSvcA");
    DropService(L"Orm5StageSvcB");
    ok(make_service_package(L"svc-a.msix", "Orm5StageSvcA", "localService", FALSE, Good, Path), "package\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ExpectServiceAdded("a LocalService service (administrator)", L"Orm5StageSvcA", L"NT AUTHORITY\\LocalService", &R);
    ok(make_service_package(L"svc-b.msix", "Orm5StageSvcB", "localSystem", TRUE, Good, Path), "package\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ExpectServiceAdded("a LocalSystem service and a firewall rule (administrator)", L"Orm5StageSvcB", L"LocalSystem", &R);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("a LocalSystem service and a firewall rule (standard user)", &R, 0, HR_GENERIC);
        ok(make_service_package(L"svc-a2.msix", "Orm5StageSvcA", "localService", FALSE, Good, Path), "package\n");
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("a LocalService service (standard user)", &R, 0, HR_GENERIC);
    }
}

/* The tie itself (what the service does with the worker's stream): the signed manifest of the copy against what comes. The default
 * manifest of the builder with the default publisher is the manifest of the package. */
static void TieRows(void)
{
    struct manifest_tie *Tie = NULL;
    WCHAR Path[MAX_PATH];
    HANDLE File;
    struct appxrec_file Files[3];
    struct appxrec_table Table = { Files, 2, 0 };
    BYTE Altered[4096];
    DWORD Length = (DWORD)strlen(pk_default_manifest), Half = Length / 2;

    ok(make_package(L"tie.msix", "CN=Test", NULL, NULL, 0, NULL, Path), "package\n");
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "tie: open %ls: %lu\n", Path, GetLastError());
    if (File == INVALID_HANDLE_VALUE) return;
    ok(appx_tie_load(File, &Tie) && Tie, "tie: the signed manifest is not read: %lu\n", GetLastError());
    CloseHandle(File);
    if (!Tie) return;
    memset(Files, 0, sizeof(Files));
    Files[0].kind = APPXW_KIND_PAYLOAD; Files[0].size = 3; Files[0].path = (WCHAR *)L"Assets\\Logo.png";
    Files[1].kind = APPXW_KIND_PAYLOAD; Files[1].size = Length; Files[1].path = (WCHAR *)L"AppxManifest.xml";
    ok(appx_tie_table(Tie, &Table), "tie: a table with the manifest of the signed size is refused\n");
    ok(appx_tie_data(Tie, 0, (const BYTE *)"png", 3), "tie: another file's data is refused\n");
    ok(appx_tie_data(Tie, 1, (const BYTE *)pk_default_manifest, Half) && appx_tie_data(Tie, 1, (const BYTE *)pk_default_manifest + Half, Length - Half) &&
       appx_tie_end(Tie, 1), "tie: the signed bytes in two pieces are refused\n");
    ok(!appx_tie_data(Tie, 1, (const BYTE *)"x", 1), "tie: a byte beyond the signed manifest is accepted\n");

    /* a manifest that differs: one byte, in the middle of the stream */
    ok(appx_tie_table(Tie, &Table), "tie: table\n");
    memcpy(Altered, pk_default_manifest, Length);
    Altered[Half] ^= 1;
    ok(!appx_tie_data(Tie, 1, Altered, Length), "tie: a manifest that differs in one byte is accepted\n");
    ok(appx_tie_table(Tie, &Table), "tie: table\n");
    ok(appx_tie_data(Tie, 1, (const BYTE *)pk_default_manifest, Length - 1) && !appx_tie_end(Tie, 1), "tie: a manifest one byte short is accepted\n");
    /* the table: a manifest of another size, two manifests, none, or the name only in a footprint part */
    Files[1].size = Length + 1;
    ok(!appx_tie_table(Tie, &Table), "tie: a table with a manifest of another size is accepted\n");
    Files[1].size = Length;
    Files[2] = Files[1];
    Table.count = 3;
    ok(!appx_tie_table(Tie, &Table), "tie: a table with two manifests is accepted\n");
    Table.count = 1;
    ok(!appx_tie_table(Tie, &Table), "tie: a table without a manifest is accepted\n");
    Table.count = 2;
    Files[1].kind = APPXW_KIND_FOOTPRINT;
    ok(!appx_tie_table(Tie, &Table), "tie: a footprint part named like the manifest is taken for it\n");
    appx_tie_free(Tie);
}

/* ---- the Publisher of a manifest against the Subject of the signer (publisher.h) ---- */

/* the publisher strings of the EV-shaped end-to-end rows (the signer's subject is encoded C first; ENC is that order, REV its reverse) */
#define EV_ENC(country, cn) "C=" country ", OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, OID.1.3.6.1.4.1.311.60.2.1.3=XX, " \
                            "OID.2.5.4.15=Private Organization, SERIALNUMBER=000000001, CN=" cn
#define EV_REV(country, cn) "CN=" cn ", SERIALNUMBER=000000001, OID.2.5.4.15=Private Organization, " \
                            "OID.1.3.6.1.4.1.311.60.2.1.3=XX, OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, C=" country
#if APPX_PUBLISHER_STRING_IS_REVERSE
#define EV_ACCEPTED(country)  EV_REV(country, "Example Corp Ltd")
#define EV_REFUSED(country)   EV_ENC(country, "Example Corp Ltd")
#define EV_ACCEPTED_CASE()    EV_REV("XX", "example corp ltd")
#else
#define EV_ACCEPTED(country)  EV_ENC(country, "Example Corp Ltd")
#define EV_REFUSED(country)   EV_REV(country, "Example Corp Ltd")
#define EV_ACCEPTED_CASE()    EV_ENC("XX", "example corp ltd")
#endif


struct pub_attr { PCSTR oid; PCWSTR text; DWORD type; DWORD length; };    /* LENGTH 0: wcslen(TEXT) */

/* the DER name of ATTRS (one attribute per RDN), in the order given or reversed */
static BOOL EncodeSubject(const struct pub_attr *Attrs, DWORD Count, BOOL Reverse, CERT_NAME_BLOB *Blob)
{
    CERT_RDN Rdns[70];
    CERT_RDN_ATTR Items[70];
    CERT_NAME_INFO Info = { Count, Rdns };
    DWORD i;
    BOOL Blob_raw = FALSE;

    Blob->pbData = NULL;
    Blob->cbData = 0;
    for (i = 0; i < Count; i++)
    {
        const struct pub_attr *a = &Attrs[Reverse ? Count - 1 - i : i];

        Items[i].pszObjId = (LPSTR)a->oid;
        Items[i].dwValueType = a->type;
        if (a->type == CERT_RDN_ENCODED_BLOB) { Items[i].Value.cbData = a->length; Blob_raw = TRUE; }
        else Items[i].Value.cbData = (a->length ? a->length : (DWORD)wcslen(a->text)) * sizeof(WCHAR);
        Items[i].Value.pbData = (BYTE *)a->text;
        Rdns[i].cRDNAttr = 1;
        Rdns[i].rgRDNAttr = &Items[i];
    }
    return CryptEncodeObjectEx(X509_ASN_ENCODING, Blob_raw ? X509_NAME : X509_UNICODE_NAME, &Info, CRYPT_ENCODE_ALLOC_FLAG, NULL, &Blob->pbData, &Blob->cbData);
}

static BOOL EncodeSubjectMany(const struct pub_attr *Attrs, DWORD Count, CERT_NAME_BLOB *Blob)
{
    return EncodeSubject(Attrs, Count, FALSE, Blob);
}

static void PublisherRow(const char *What, PCWSTR Publisher, const struct pub_attr *Attrs, DWORD Count, BOOL Reverse, BOOL Expected)
{
    CERT_NAME_BLOB Subject;
    BOOL Result;

    if (!EncodeSubject(Attrs, Count, Reverse, &Subject)) { ok(0, "%s: the test subject does not encode: %lu\n", What, GetLastError()); return; }
    Result = appx_publisher_matches(Publisher, &Subject);
    ok(Result == Expected, "%s: matches %d, expected %d\n", What, Result, Expected);
    LocalFree(Subject.pbData);
}


/* ---- names made by hand (CryptEncodeObject cannot write these) ---- */

static void RawRow(const char *What, PCWSTR Publisher, const BYTE *Der, DWORD Length, BOOL Expected)
{
    CERT_NAME_BLOB Subject;
    BOOL Result;

    Subject.pbData = (BYTE *)Der;
    Subject.cbData = Length;
    Result = appx_publisher_matches(Publisher, &Subject);
    ok(Result == Expected, "%s: matches %d, expected %d\n", What, Result, Expected);
}

/* Name { RDN { SEQUENCE { OID 2.5.4.3, value } } }; VARIANT 1: the value length in long form (not the shortest), 2: a byte after the value */
static DWORD DerCn(BYTE *Out, BYTE Tag, const BYTE *Value, BYTE Length, int Variant)
{
    BYTE Inner[64];
    DWORD n = 0, m;

    Inner[n++] = 0x06; Inner[n++] = 0x03; Inner[n++] = 0x55; Inner[n++] = 0x04; Inner[n++] = 0x03;
    Inner[n++] = Tag;
    if (Variant == 1) Inner[n++] = 0x81;
    Inner[n++] = Length;
    memcpy(Inner + n, Value, Length);
    n += Length;
    if (Variant == 2) Inner[n++] = 0x05;
    m = 0;
    Out[m++] = 0x30; Out[m++] = (BYTE)(n + 4 + 0);     /* Name */
    Out[m++] = 0x31; Out[m++] = (BYTE)(n + 2);         /* RDN */
    Out[m++] = 0x30; Out[m++] = (BYTE)n;               /* attribute */
    memcpy(Out + m, Inner, n);
    return m + n;
}

static void RawNameRows(void)
{
    BYTE Der[128];
    DWORD n;
    /* a multi-valued RDN: SET { CN = "Example Corp", C = "XX" } */
    static const BYTE Multi[] = { 0x30, 0x22, 0x31, 0x20,
        0x30, 0x13, 0x06, 0x03, 0x55, 0x04, 0x03, 0x0c, 0x0c, 'E','x','a','m','p','l','e',' ','C','o','r','p',
        0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 'X','X' };

    RawRow("a multi-valued RDN against a string of its attributes", L"CN=Example Corp, C=XX", Multi, sizeof(Multi), FALSE);
    RawRow("a multi-valued RDN against its first attribute", L"CN=Example Corp", Multi, sizeof(Multi), FALSE);

    n = DerCn(Der, 0x0c, (const BYTE *)"Example Corp", 12, 0);
    RawRow("the hand-made name itself (control)", L"CN=Example Corp", Der, n, TRUE);
    n = DerCn(Der, 0x0c, (const BYTE *)"Example Corp", 12, 1);
    RawRow("a length in long form that is not the shortest", L"CN=Example Corp", Der, n, FALSE);
    n = DerCn(Der, 0x0c, (const BYTE *)"Example Corp", 12, 2);
    RawRow("a byte after the value", L"CN=Example Corp", Der, n, FALSE);
    n = DerCn(Der, 0x14, (const BYTE *)"\xe9", 1, 0);
    RawRow("a Teletex value with a byte of 0x80 or more", L"CN=\x00e9", Der, n, FALSE);
    n = DerCn(Der, 0x0c, (const BYTE *)"\xc0\xaf", 2, 0);
    RawRow("an overlong UTF-8 value", L"CN=/", Der, n, FALSE);
    n = DerCn(Der, 0x0c, (const BYTE *)"/", 1, 0);
    RawRow("the same value, not overlong (control)", L"CN=/", Der, n, TRUE);
}

/* the edges of the 64 RDN cap, on both sides */
static void CapRows(void)
{
    struct pub_attr Many[70];
    WCHAR Text[70 * 12 + 1];
    DWORD i, Count;

    for (Count = 64; Count <= 65; Count++)
    {
        CERT_NAME_BLOB Subject;
        BOOL Result;

        Text[0] = 0;
        for (i = 0; i < Count; i++)
        {
            Many[i].oid = "2.5.4.3"; Many[i].text = L"Example Corp"; Many[i].type = CERT_RDN_UTF8_STRING; Many[i].length = 0;
            lstrcatW(Text, i ? L", CN=a" : L"CN=a");
            Many[i].text = L"a";
        }
        if (!EncodeSubjectMany(Many, Count, &Subject)) { ok(0, "%lu RDNs do not encode: %lu\n", Count, GetLastError()); continue; }
        Result = appx_publisher_matches(Text, &Subject);
        ok(Result == (Count == 64), "%lu RDNs: matches %d\n", Count, Result);
        LocalFree(Subject.pbData);
    }
}

/* the direction of the Publisher string is APPX_PUBLISHER_STRING_IS_REVERSE (publisher.h): the rows follow it */
#define ACCEPT_REV (APPX_PUBLISHER_STRING_IS_REVERSE != 0)

static void PublisherRows(void)
{
    static const WCHAR Nul[] = L"Example Corp\0Evil";
    struct pub_attr Ev[] = {
        { "2.5.4.6", L"XX", CERT_RDN_PRINTABLE_STRING, 0 },
        { "1.3.6.1.4.1.311.60.2.1.2", L"Examplestate", CERT_RDN_UTF8_STRING, 0 },
        { "1.3.6.1.4.1.311.60.2.1.3", L"XX", CERT_RDN_PRINTABLE_STRING, 0 },
        { "2.5.4.15", L"Private Organization", CERT_RDN_UTF8_STRING, 0 },
        { "2.5.4.5", L"000000001", CERT_RDN_PRINTABLE_STRING, 0 },
        { "2.5.4.3", L"Example Corp Ltd", CERT_RDN_UTF8_STRING, 0 },
    };
    /* the string of the subject, last RDN first (what a tool writes with the reverse flag) */
    static const WCHAR EvText[] = L"CN=Example Corp Ltd, SERIALNUMBER=000000001, OID.2.5.4.15=Private Organization, "
                                  L"OID.1.3.6.1.4.1.311.60.2.1.3=XX, OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, C=XX";
    static const WCHAR EvForward[] = L"C=XX, OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, OID.1.3.6.1.4.1.311.60.2.1.3=XX, "
                                     L"OID.2.5.4.15=Private Organization, SERIALNUMBER=000000001, CN=Example Corp Ltd";
    static const WCHAR EvTextShort[] = L"CN=Example Corp Ltd, SERIALNUMBER=000000001, OID.2.5.4.15=Private Organization";
    static const WCHAR EvForwardShort[] = L"C=XX, OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, OID.1.3.6.1.4.1.311.60.2.1.3=XX, "
                                          L"OID.2.5.4.15=Private Organization, SERIALNUMBER=000000001";
    /* the string the compare accepts for the subject Ev (encoded C first), and the same with one attribute less */
    const WCHAR *EvAccepted = ACCEPT_REV ? EvText : EvForward;
    const WCHAR *EvAcceptedShort = ACCEPT_REV ? EvTextShort : EvForwardShort;
    struct pub_attr Mod[6];
    struct pub_attr One[] = { { "2.5.4.3", L"Example Corp", CERT_RDN_UTF8_STRING, 0 } };
    struct pub_attr Octets[] = { { "2.5.4.3", (PCWSTR)"\x04\x03" "abc", CERT_RDN_ENCODED_BLOB, 5 } };
    struct pub_attr WithNul[] = { { "2.5.4.3", Nul, CERT_RDN_BMP_STRING, 17 } };
    struct pub_attr Two[] = { { "2.5.4.3", L"Example Corp", CERT_RDN_PRINTABLE_STRING, 0 }, { "2.5.4.6", L"XX", CERT_RDN_PRINTABLE_STRING, 0 } };

    /* the made-up EV-shaped subject: UTF8 and Printable values against the string, in the reverse and in the encoded order */
    PublisherRow("EV subject, string in the encoded order", EvForward, Ev, 6, FALSE, !ACCEPT_REV);
    PublisherRow("EV subject, string in the reverse of the encoded order", EvText, Ev, 6, FALSE, ACCEPT_REV);
    PublisherRow("EV subject encoded the other way round (string = encoded order)", EvText, Ev, 6, TRUE, !ACCEPT_REV);
    PublisherRow("EV subject encoded the other way round (string = its reverse)", EvForward, Ev, 6, TRUE, ACCEPT_REV);
    memcpy(Mod, Ev, sizeof(Mod));
    Mod[1].type = CERT_RDN_PRINTABLE_STRING; Mod[3].type = CERT_RDN_BMP_STRING; Mod[5].type = CERT_RDN_PRINTABLE_STRING;
    PublisherRow("other string types, same text", EvAccepted, Mod, 6, FALSE, TRUE);
    /* two different subjects never match */
    memcpy(Mod, Ev, sizeof(Mod)); Mod[5].text = L"Example Corp Ltd.";
    PublisherRow("a value with one more character", EvAccepted, Mod, 6, FALSE, FALSE);
    memcpy(Mod, Ev, sizeof(Mod)); Mod[5].text = L"example corp ltd";
    PublisherRow("a value in another case", EvAccepted, Mod, 6, FALSE, FALSE);
    memcpy(Mod, Ev, sizeof(Mod)); Mod[3].oid = "2.5.4.16";
    PublisherRow("another OID", EvAccepted, Mod, 6, FALSE, FALSE);
    memcpy(Mod, Ev, sizeof(Mod)); Mod[1] = Ev[2]; Mod[2] = Ev[1];
    PublisherRow("two attributes swapped", EvAccepted, Mod, 6, FALSE, FALSE);
    PublisherRow("a subject with one attribute less", EvAccepted, Ev, 5, FALSE, FALSE);
    PublisherRow("a string with one attribute less", EvAcceptedShort, Ev, 6, FALSE, FALSE);
    PublisherRow("one attribute", L"CN=Example Corp", One, 1, FALSE, TRUE);
    PublisherRow("a value with an embedded NUL against its prefix", L"CN=Example Corp", WithNul, 1, FALSE, FALSE);
    PublisherRow("a value that is an octet string", L"CN=Example Corp", Octets, 1, FALSE, FALSE);
    PublisherRow("two attributes, string = the encoded order", L"CN=Example Corp, C=XX", Two, 2, FALSE, !ACCEPT_REV);
    PublisherRow("two attributes, string = the reverse of the encoded order", L"C=XX, CN=Example Corp", Two, 2, FALSE, ACCEPT_REV);
    PublisherRow("a string that names CN twice against a CN and a C", L"CN=Example Corp, OID.2.5.4.3=Example Corp", Two, 2, FALSE, FALSE);
    RawNameRows();
    CapRows();
    PublisherRow("an empty string", L"", One, 1, FALSE, FALSE);
    PublisherRow("not an X.500 string", L"Example Corp", One, 1, FALSE, FALSE);
    PublisherRow("an unknown key name", L"X=Example Corp", One, 1, FALSE, FALSE);
    ok(!appx_publisher_matches(L"CN=Example Corp", NULL), "a NULL subject matches\n");
}

/* ---- the shell starts an application of an installed package (shell32 SHELL_ActivatePackagedApp, explorer.exe shell:AppsFolder\...) ---- */

static BOOL FindToolProcess(BOOL Kill)
{
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    HANDLE Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    BOOL Found = FALSE;

    if (Snap == INVALID_HANDLE_VALUE) return FALSE;
    if (Process32FirstW(Snap, &Entry))
    {
        do
        {
            /* a program that the package's program started (it waits with ping: its directory is the package's) is ended with it */
            if (Kill && !_wcsicmp(Entry.szExeFile, L"ping.exe"))
            {
                HANDLE Process = OpenProcess(PROCESS_TERMINATE, FALSE, Entry.th32ProcessID);

                if (Process)
                {
                    TerminateProcess(Process, 1);
                    CloseHandle(Process);
                }
            }
            if (!_wcsicmp(Entry.szExeFile, L"Tool.exe"))
            {
                HANDLE Process = OpenProcess(PROCESS_TERMINATE, FALSE, Entry.th32ProcessID);

                Found = TRUE;
                if (Process)
                {
                    if (Kill) TerminateProcess(Process, 1);
                    CloseHandle(Process);
                }
            }
        } while (Process32NextW(Snap, &Entry));
    }
    CloseHandle(Snap);
    return Found;
}

/* the elevation and the integrity level of the token of a process */
static BOOL ProcessLevel(DWORD Pid, DWORD *Elevated, DWORD *Level)
{
    HANDLE Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Pid), Token;
    TOKEN_ELEVATION Elevation;
    BYTE Label[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_MANDATORY_LABEL)];
    DWORD Size;
    BOOL Ok = FALSE;

    *Elevated = 0;
    *Level = SECURITY_MANDATORY_MEDIUM_RID;
    if (!Process) return FALSE;
    if (OpenProcessToken(Process, TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size)) *Elevated = Elevation.TokenIsElevated;
        if (GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Label), &Size))
        {
            PSID Sid = ((TOKEN_MANDATORY_LABEL *)Label)->Label.Sid;

            *Level = *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1);
        }
        Ok = TRUE;
        CloseHandle(Token);
    }
    CloseHandle(Process);
    return Ok;
}

/* a Start menu shortcut of the calling user that carries the application id Aumid (what the deployment service writes for a package) and
 * starts Target with Arguments; Path receives its file name. */
static BOOL MakeAumidLink(PCWSTR Name, PCWSTR Aumid, PCWSTR Target, PCWSTR Arguments, PWSTR Path)
{
    static const GUID Clsid = { 0x00021401, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    static const GUID IidLink = { 0x000214F9, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    static const GUID IidStore = { 0x886D8EEB, 0x8CF2, 0x4446, { 0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99 } };
    static const GUID KeyAumid = { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } };
    IShellLinkW *Link = NULL;
    IPersistFile *File = NULL;
    IPropertyStore *Store = NULL;
    WCHAR Dir[MAX_PATH];
    BOOL Ok = FALSE;
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, NULL, 0, Dir)))
    {
        if (SUCCEEDED(Init)) CoUninitialize();
        return FALSE;
    }
    _snwprintf(Path, MAX_PATH, L"%ls\\%ls", Dir, Name);
    if (SUCCEEDED(CoCreateInstance(&Clsid, NULL, CLSCTX_INPROC_SERVER, &IidLink, (void **)&Link)))
    {
        Link->lpVtbl->SetPath(Link, Target);
        Link->lpVtbl->SetArguments(Link, Arguments);
        if (SUCCEEDED(Link->lpVtbl->QueryInterface(Link, &IidStore, (void **)&Store)))
        {
            PROPERTYKEY Key;
            PROPVARIANT Value;

            Key.fmtid = KeyAumid;
            Key.pid = 5;
            PropVariantInit(&Value);
            Value.vt = VT_LPWSTR;
            Value.pwszVal = (PWSTR)Aumid;
            if (SUCCEEDED(Store->lpVtbl->SetValue(Store, &Key, &Value))) Store->lpVtbl->Commit(Store);
            Store->lpVtbl->Release(Store);
        }
        if (SUCCEEDED(Link->lpVtbl->QueryInterface(Link, &IID_IPersistFile, (void **)&File)))
        {
            Ok = SUCCEEDED(File->lpVtbl->Save(File, Path, TRUE));
            File->lpVtbl->Release(File);
        }
        Link->lpVtbl->Release(Link);
    }
    if (SUCCEEDED(Init)) CoUninitialize();
    return Ok;
}

static BOOL ShellStart(PCWSTR Name, PCWSTR Parameters, HANDLE *Process, DWORD *Error, DWORD_PTR *InstApp)
{
    SHELLEXECUTEINFOW Info;
    BOOL Ok;

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    Info.lpFile = Name;
    Info.lpParameters = Parameters;
    Info.nShow = SW_HIDE;
    SetLastError(0);
    Ok = ShellExecuteExW(&Info);
    *Error = GetLastError();
    *Process = Info.hProcess;
    *InstApp = (DWORD_PTR)Info.hInstApp;
    return Ok;
}


/* ---- rows of the review of the applications folder (54-1 .. 54-4) ---- */

/* deny the read of the machine's package records to the user of this process (Deny TRUE) and give back what was there (FALSE): what a caller sees when
 * it cannot read the record. The deny entry is for this user only: the service is not affected. */
static PACL g_pk_old_dacl;
static PSECURITY_DESCRIPTOR g_pk_old_sd;

static BOOL PackagesReadDenied(BOOL Deny)
{
    HANDLE Token;
    HKEY Key = NULL;
    BOOL Ok = FALSE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
    {
        struct { DWORD Count; LUID_AND_ATTRIBUTES P[2]; } Two;

        Two.Count = 2;
        LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &Two.P[0].Luid);
        LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Two.P[1].Luid);
        Two.P[0].Attributes = Two.P[1].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(Token, FALSE, (PTOKEN_PRIVILEGES)&Two, 0, NULL, NULL);
        CloseHandle(Token);
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages", REG_OPTION_BACKUP_RESTORE,
                      READ_CONTROL | WRITE_DAC | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        return FALSE;
    if (Deny)
    {
        BYTE Buffer[256];
        DWORD Size = sizeof(Buffer);
        PACL New = NULL;
        EXPLICIT_ACCESSW Access;

        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        {
            if (GetTokenInformation(Token, TokenUser, Buffer, Size, &Size) &&
                GetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &g_pk_old_dacl, NULL, &g_pk_old_sd) == ERROR_SUCCESS)
            {
                memset(&Access, 0, sizeof(Access));
                Access.grfAccessPermissions = KEY_READ;
                Access.grfAccessMode = DENY_ACCESS;
                Access.grfInheritance = NO_INHERITANCE;
                Access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
                Access.Trustee.TrusteeType = TRUSTEE_IS_USER;
                Access.Trustee.ptstrName = (LPWSTR)((TOKEN_USER *)Buffer)->User.Sid;
                if (SetEntriesInAclW(1, &Access, g_pk_old_dacl, &New) == ERROR_SUCCESS)
                {
                    Ok = SetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, New, NULL) == ERROR_SUCCESS;
                    LocalFree(New);
                }
            }
            CloseHandle(Token);
        }
    }
    else if (g_pk_old_sd)
    {
        Ok = SetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, g_pk_old_dacl, NULL) == ERROR_SUCCESS;
        LocalFree(g_pk_old_sd);
        g_pk_old_sd = NULL;
        g_pk_old_dacl = NULL;
    }
    RegCloseKey(Key);
    return Ok;
}

/* ShellExecuteEx with the given mask bits (and no item list) */
static BOOL ShellStartMask(PCWSTR Name, PCWSTR Parameters, ULONG Mask, HANDLE *Process, DWORD *Error, DWORD_PTR *InstApp)
{
    SHELLEXECUTEINFOW Info;
    BOOL Ok;

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | Mask;
    Info.lpFile = Name;
    Info.lpParameters = Parameters;
    Info.nShow = SW_HIDE;
    SetLastError(0);
    Ok = ShellExecuteExW(&Info);
    *Error = GetLastError();
    *Process = Info.hProcess;
    *InstApp = (DWORD_PTR)Info.hInstApp;
    return Ok;
}

/* a per-user class NitroAppxRowClass whose open command runs cmd.exe with "exit 5", and (Ext) a per-user extension key that points to it */
static void ClassKeysRemove(PCWSTR Ext)
{
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass\\shell\\open\\command");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass\\shell\\open");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass\\shell");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass");
    if (Ext && *Ext)
    {
        WCHAR Key[MAX_PATH];

        _snwprintf(Key, _countof(Key), L"Software\\Classes\\%ls", Ext);
        RegDeleteKeyW(HKEY_CURRENT_USER, Key);
    }
}

static BOOL ClassKeysRemoveChecked(PCWSTR Ext)
{
    HKEY Key;
    WCHAR Name[MAX_PATH];
    BOOL Gone;

    ClassKeysRemove(Ext);
    Gone = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass", 0, KEY_READ, &Key) == ERROR_FILE_NOT_FOUND;
    if (!Gone) RegCloseKey(Key);
    if (Gone && Ext && *Ext)
    {
        _snwprintf(Name, _countof(Name), L"Software\\Classes\\%ls", Ext);
        Gone = RegOpenKeyExW(HKEY_CURRENT_USER, Name, 0, KEY_READ, &Key) == ERROR_FILE_NOT_FOUND;
        if (!Gone) RegCloseKey(Key);
    }
    return Gone;
}

static BOOL ClassKeysMake(PCWSTR Ext, PCWSTR Cmd)
{
    HKEY Class, Extension;
    WCHAR Command[MAX_PATH + 32], Key[MAX_PATH];
    BOOL Ok = FALSE;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\NitroAppxRowClass\\shell\\open\\command", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Class, NULL) != ERROR_SUCCESS)
        return FALSE;
    _snwprintf(Command, _countof(Command), L"\"%ls\" /c exit 5", Cmd);
    RegSetValueExW(Class, NULL, 0, REG_SZ, (const BYTE *)Command, (DWORD)(wcslen(Command) + 1) * sizeof(WCHAR));
    RegCloseKey(Class);
    if (Ext && *Ext)
    {
        _snwprintf(Key, _countof(Key), L"Software\\Classes\\%ls", Ext);
        if (RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Extension, NULL) == ERROR_SUCCESS)
        {
            RegSetValueExW(Extension, NULL, 0, REG_SZ, (const BYTE *)L"NitroAppxRowClass", 18 * sizeof(WCHAR));
            RegCloseKey(Extension);
            Ok = TRUE;
        }
    }
    else Ok = TRUE;
    if (!Ok) ClassKeysRemove(Ext);
    return Ok;
}

/* ShellExecuteEx with a class name (SEE_MASK_CLASSNAME) */
static BOOL ShellStartClass(PCWSTR Name, PCWSTR Class, PCWSTR Parameters, HANDLE *Process, DWORD *Error, DWORD_PTR *InstApp)
{
    SHELLEXECUTEINFOW Info;
    BOOL Ok;

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_CLASSNAME;
    Info.lpFile = Name;
    Info.lpClass = Class;
    Info.lpParameters = Parameters;
    Info.nShow = SW_HIDE;
    SetLastError(0);
    Ok = ShellExecuteExW(&Info);
    *Error = GetLastError();
    *Process = Info.hProcess;
    *InstApp = (DWORD_PTR)Info.hInstApp;
    return Ok;
}

/* a directory junction Junction -> Target (both existing or creatable by an administrator) */
static BOOL MakeStoreJunction(PCWSTR Junction, PCWSTR Target)
{
    struct { DWORD Tag; WORD DataLength, Reserved, SubOffset, SubLength, PrintOffset, PrintLength; WCHAR Path[2 * MAX_PATH]; } Reparse;
    WCHAR Substitute[MAX_PATH + 8];
    HANDLE Handle;
    DWORD Bytes, Sub;
    BOOL Ok;

    if (!CreateDirectoryW(Junction, NULL)) return FALSE;
    Handle = CreateFileW(Junction, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (Handle == INVALID_HANDLE_VALUE) { RemoveDirectoryW(Junction); return FALSE; }
    _snwprintf(Substitute, _countof(Substitute), L"\\??\\%ls", Target);
    Sub = (DWORD)wcslen(Substitute) * sizeof(WCHAR);
    memset(&Reparse, 0, sizeof(Reparse));
    Reparse.Tag = 0xA0000003;                                   /* IO_REPARSE_TAG_MOUNT_POINT */
    Reparse.SubOffset = 0;
    Reparse.SubLength = (WORD)Sub;
    Reparse.PrintOffset = (WORD)(Sub + sizeof(WCHAR));
    Reparse.PrintLength = 0;
    memcpy(Reparse.Path, Substitute, Sub);
    Reparse.DataLength = (WORD)(8 + Sub + 2 * sizeof(WCHAR));
    Ok = DeviceIoControl(Handle, 0x900A4, &Reparse, 8 + Reparse.DataLength, NULL, 0, &Bytes, NULL);   /* FSCTL_SET_REPARSE_POINT */
    CloseHandle(Handle);
    if (!Ok) RemoveDirectoryW(Junction);
    return Ok;
}

/* a program below the package store: the store is owned by SYSTEM (an administrator cannot write there), so a SYSTEM task runs this program
 * with "store make|remove <full name> <result file>", which puts a copy of cmd.exe at <ProgramFiles>\WindowsApps\<full name>\Tool.exe or takes it away */
static BOOL StoreProgramDo(PCWSTR What, PCWSTR Full)
{
    WCHAR Pf[MAX_PATH], Dir[MAX_PATH], Program[MAX_PATH], Cmd[MAX_PATH];

    if (!GetEnvironmentVariableW(L"ProgramFiles", Pf, MAX_PATH)) wcscpy(Pf, L"C:\\Program Files");
    _snwprintf(Dir, MAX_PATH, L"%ls\\WindowsApps\\%ls", Pf, Full);
    _snwprintf(Program, MAX_PATH, L"%ls\\Tool.exe", Dir);
    if (!wcscmp(What, L"make"))
    {
        GetSystemDirectoryW(Cmd, MAX_PATH);
        wcscat(Cmd, L"\\cmd.exe");
        return CreateDirectoryW(Dir, NULL) && CopyFileW(Cmd, Program, FALSE);
    }
    if (!DeleteFileW(Program) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) return FALSE;
    return RemoveDirectoryW(Dir) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
}

/* run a command line and wait for it; the exit code (0xdead when it did not start or did not end) */
static DWORD RunTool(PCWSTR CommandLine)
{
    WCHAR Command[MAX_PATH * 3];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    DWORD Code = 0xdead;

    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_HIDE;
    wcscpy(Command, CommandLine);
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        if (WaitForSingleObject(Info.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Info.hProcess, &Code);
        CloseHandle(Info.hThread); CloseHandle(Info.hProcess);
    }
    return Code;
}

/* the task of the store program: SYSTEM, with a start date long past (it does not fire by itself), and the program does nothing unless the
 * file Result exists and is empty (the caller makes it before the run and deletes it after: a late run of a task that was left finds nothing) */
static BOOL StoreTaskDelete(void)
{
    RunTool(L"schtasks.exe /delete /tn NitroStore /f");
    return RunTool(L"schtasks.exe /query /tn NitroStore") != 0;   /* the query of a task that is not there fails */
}

/* a task of a test is gone (deleted, and the query of it fails) */
static BOOL TaskGone(PCWSTR Name)
{
    WCHAR Command[128];

    _snwprintf(Command, _countof(Command), L"schtasks.exe /delete /tn %ls /f", Name);
    RunTool(Command);
    _snwprintf(Command, _countof(Command), L"schtasks.exe /query /tn %ls", Name);
    return RunTool(Command) != 0;
}

/* The tasks that run this program as SYSTEM (NitroHandoff, NitroUpgrade) have a start date long past, so they do not fire by themselves, and their
 * program does nothing unless the file <result>.armed exists: the caller makes it before the run and deletes it after (a task that is left and runs
 * later finds nothing). */
static void ArmedName(PCWSTR Result, WCHAR *Out)
{
    _snwprintf(Out, MAX_PATH + 8, L"%ls.armed", Result);
}

static BOOL ArmResult(PCWSTR Result)
{
    WCHAR Marker[MAX_PATH + 8];
    HANDLE File;

    ArmedName(Result, Marker);
    File = CreateFileW(Marker, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) return FALSE;
    CloseHandle(File);
    return TRUE;
}

static void DisarmResult(PCWSTR Result)
{
    WCHAR Marker[MAX_PATH + 8];

    ArmedName(Result, Marker);
    ok(DeleteFileW(Marker) || GetLastError() == ERROR_FILE_NOT_FOUND, "the marker %ls is still there: %lu\n", Marker, GetLastError());
}

static BOOL ResultArmed(PCWSTR Result)
{
    WCHAR Marker[MAX_PATH + 8];

    ArmedName(Result, Marker);
    return GetFileAttributesW(Marker) != INVALID_FILE_ATTRIBUTES;
}

static BOOL StoreProgramTask(PCWSTR What, PCWSTR Full)
{
    WCHAR Exe[MAX_PATH], Result[MAX_PATH], Command[MAX_PATH * 3];
    HANDLE File;
    DWORD Tries, Read = 0;
    char Text[8] = "";
    BOOL Done = FALSE;

    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    _snwprintf(Result, _countof(Result), L"%ls\\store.txt", g_dir);
    DeleteFileW(Result);
    if (wcschr(Exe, L' ') || wcschr(Result, L' ')) return FALSE;
    File = CreateFileW(Result, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_NEW, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) return FALSE;
    CloseHandle(File);
    StoreTaskDelete();
    _snwprintf(Command, _countof(Command), L"schtasks.exe /create /tn NitroStore /tr \"%ls AppxStage store %ls %ls %ls\" /sc once /sd 01/01/2020 /st 00:00 /ru SYSTEM /f", Exe, What, Full, Result);
    if (RunTool(Command) == 0 && RunTool(L"schtasks.exe /run /tn NitroStore") == 0)
    {
        for (Tries = 0; Tries < 120 && !Done; Tries++)
        {
            File = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (File != INVALID_HANDLE_VALUE)
            {
                Done = ReadFile(File, Text, sizeof(Text) - 1, &Read, NULL) && Read;
                CloseHandle(File);
            }
            if (!Done) Sleep(500);
        }
    }
    ok(StoreTaskDelete(), "store task: the task NitroStore is still there\n");
    ok(DeleteFileW(Result), "store task: the result file: %lu\n", GetLastError());
    return Done && Text[0] == '1';
}

/* what a run that was killed (or whose undo failed) can leave behind: the deny entry on the package records (it survives a restart and breaks every
 * later start of a packaged application by this user), a directory made below the package store, the task NitroStore, a substituted drive that
 * points to the store, a junction in TEMP, the class keys and the two shortcuts of the rows. Done at the start and at the end of AppxStage. */
static void PackagesHealAcl(void)
{
    HANDLE Token;
    HKEY Key = NULL;
    BYTE Buffer[256];
    DWORD Size = sizeof(Buffer);
    PACL Dacl = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL;
    PSID Me = NULL;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
    {
        struct { DWORD Count; LUID_AND_ATTRIBUTES P[2]; } Two;

        Two.Count = 2;
        LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &Two.P[0].Luid);
        LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Two.P[1].Luid);
        Two.P[0].Attributes = Two.P[1].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(Token, FALSE, (PTOKEN_PRIVILEGES)&Two, 0, NULL, NULL);
        if (GetTokenInformation(Token, TokenUser, Buffer, Size, &Size)) Me = ((TOKEN_USER *)Buffer)->User.Sid;
        CloseHandle(Token);
    }
    if (!Me || RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages", REG_OPTION_BACKUP_RESTORE,
                             READ_CONTROL | WRITE_DAC | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        return;
    if (GetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &Dacl, NULL, &Sd) == ERROR_SUCCESS && Dacl)
    {
        DWORD i, Removed = 0;

        for (i = Dacl->AceCount; i > 0; i--)
        {
            ACE_HEADER *Ace;

            /* the entry of PackagesReadDenied and no other: deny, KEY_READ, no inheritance flags, this user */
            if (GetAce(Dacl, i - 1, (void **)&Ace) && Ace->AceType == ACCESS_DENIED_ACE_TYPE && Ace->AceFlags == 0 &&
                ((ACCESS_DENIED_ACE *)Ace)->Mask == KEY_READ && EqualSid((PSID)&((ACCESS_DENIED_ACE *)Ace)->SidStart, Me))
            {
                DeleteAce(Dacl, i - 1);
                Removed++;
            }
        }
        if (Removed)
        {
            ok(SetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, Dacl, NULL) == ERROR_SUCCESS,
               "self-heal: the deny entry of an earlier run could not be taken from the package records\n");
            trace("self-heal: %lu deny entries of this user taken from the package records\n", Removed);
        }
    }
    if (Sd) LocalFree(Sd);
    RegCloseKey(Key);
}

/* the extension keys (".App_<publisher id>!App") that point to the class of the rows */
static void ClassExtensionsHeal(void)
{
    HKEY Classes;
    DWORD Index, Len;
    WCHAR Name[MAX_PATH], Value[64], Names[8][MAX_PATH];
    int Count = 0, k;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_READ, &Classes) != ERROR_SUCCESS) return;
    for (Index = 0; ; Index++)
    {
        HKEY Sub;
        DWORD Size = sizeof(Value) - sizeof(WCHAR), Type;

        Len = _countof(Name);
        if (RegEnumKeyExW(Classes, Index, Name, &Len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (_wcsnicmp(Name, L".App_", 5) || Count >= 8) continue;
        if (RegOpenKeyExW(Classes, Name, 0, KEY_QUERY_VALUE, &Sub) != ERROR_SUCCESS) continue;
        Value[0] = 0;
        if (RegQueryValueExW(Sub, NULL, NULL, &Type, (BYTE *)Value, &Size) == ERROR_SUCCESS && Type == REG_SZ)
        {
            Value[Size / sizeof(WCHAR)] = 0;
            if (!_wcsicmp(Value, L"NitroAppxRowClass")) wcscpy(Names[Count++], Name);
        }
        RegCloseKey(Sub);
    }
    RegCloseKey(Classes);
    for (k = 0; k < Count; k++)
    {
        trace("self-heal: the extension key %ls is taken away\n", Names[k]);
        ClassKeysRemove(Names[k]);
    }
}

/* the class of the folder that an item list binds to as its parent */
static BOOL ParentIsAppsFolder(PIDLIST_ABSOLUTE List)
{
    static const GUID AppsFolder = { 0x4234D49B, 0x0245, 0x4DF3, { 0xB7, 0x80, 0x38, 0x93, 0x94, 0x34, 0x56, 0xE1 } };
    IShellFolder *Folder = NULL;
    IPersist *Persist = NULL;
    PCUITEMID_CHILD Child = NULL;
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CLSID Class = { 0 };
    BOOL Same = FALSE;

    if (SUCCEEDED(SHBindToParent(List, &IID_IShellFolder, (void **)&Folder, &Child)) && Folder)
    {
        if (SUCCEEDED(Folder->lpVtbl->QueryInterface(Folder, &IID_IPersist, (void **)&Persist)) && Persist)
        {
            if (SUCCEEDED(Persist->lpVtbl->GetClassID(Persist, &Class))) Same = IsEqualGUID(&Class, &AppsFolder);
            Persist->lpVtbl->Release(Persist);
        }
        Folder->lpVtbl->Release(Folder);
    }
    if (SUCCEEDED(Init)) CoUninitialize();
    return Same;
}

/* a read-only directory of the test's own directory with a desktop.ini that names the applications folder's class: a file-system folder binds it
 * through that class (the row "a list that reaches the folder without its item"); taken away again here and by the self-heal */
static void JunctionDirPath(PWSTR Dir, PWSTR Ini)
{
    _snwprintf(Dir, MAX_PATH, L"%ls\\NitroJunctionRow", g_dir);
    _snwprintf(Ini, MAX_PATH, L"%ls\\desktop.ini", Dir);
}

static void JunctionDirRemove(void)
{
    WCHAR Dir[MAX_PATH], Ini[MAX_PATH];

    JunctionDirPath(Dir, Ini);
    SetFileAttributesW(Ini, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(Ini);
    SetFileAttributesW(Dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(Dir);
}

static BOOL JunctionDirMake(void)
{
    WCHAR Dir[MAX_PATH], Ini[MAX_PATH];
    static const char Text[] = "[.ShellClassInfo]\r\nCLSID={4234D49B-0245-4DF3-B780-3893943456E1}\r\n";
    HANDLE File;
    DWORD Written;
    BOOL Done = FALSE;

    JunctionDirRemove();
    JunctionDirPath(Dir, Ini);
    if (!CreateDirectoryW(Dir, NULL)) return FALSE;
    File = CreateFileW(Ini, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        Done = WriteFile(File, Text, sizeof(Text) - 1, &Written, NULL) && Written == sizeof(Text) - 1;
        CloseHandle(File);
    }
    return Done && SetFileAttributesW(Dir, FILE_ATTRIBUTE_READONLY);
}

static void SelfHeal(void)
{
    WCHAR Pf[MAX_PATH], Pattern[MAX_PATH], Dir[MAX_PATH], Probe[MAX_PATH * 2], Store[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Handle;
    int Form;

    JunctionDirRemove();
    PackagesHealAcl();
    /* directories of the test package without a record below the store */
    if (!GetEnvironmentVariableW(L"ProgramFiles", Pf, MAX_PATH)) wcscpy(Pf, L"C:\\Program Files");
    _snwprintf(Pattern, MAX_PATH, L"%ls\\WindowsApps\\Test.App_*", Pf);
    Handle = FindFirstFileW(Pattern, &Find);
    if (Handle != INVALID_HANDLE_VALUE)
    {
        WCHAR Names[4][MAX_PATH];
        int Count = 0, k;

        do
        {
            if ((Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Count < 4) wcscpy(Names[Count++], Find.cFileName);
        } while (FindNextFileW(Handle, &Find));
        FindClose(Handle);
        for (k = 0; k < Count; k++)
        {
            /* only a directory without a package record: the directory of a staged package is not touched */
            WCHAR Record[MAX_PATH * 2];
            HKEY Key;
            LONG Open;

            _snwprintf(Record, _countof(Record), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Names[k]);
            Open = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Record, 0, KEY_READ | KEY_WOW64_64KEY, &Key);
            if (Open == ERROR_SUCCESS) RegCloseKey(Key);
            if (Open != ERROR_FILE_NOT_FOUND)
            {
                trace("self-heal: the directory %ls has a package record (or it cannot be told: %ld): not touched\n", Names[k], Open);
                continue;
            }
            trace("self-heal: the directory %ls below the package store is taken away\n", Names[k]);
            StoreProgramTask(L"remove", Names[k]);
        }
    }
    StoreTaskDelete();
    ok(TaskGone(L"NitroHandoff"), "self-heal: the task NitroHandoff is still there\n");
    ok(TaskGone(L"NitroUpgrade"), "self-heal: the task NitroUpgrade is still there\n");
    ok(TaskGone(L"NitroQuotaPost"), "self-heal: the task NitroQuotaPost is still there\n");
    /* a drive letter that points to the store */
    _snwprintf(Store, MAX_PATH, L"\\??\\%ls\\WindowsApps", Pf);
    for (Form = 'Z'; Form >= 'D'; Form--)
    {
        WCHAR Drive[3] = { (WCHAR)Form, L':', 0 };

        if (QueryDosDeviceW(Drive, Probe, _countof(Probe)) && !_wcsnicmp(Probe, Store, wcslen(Store)) &&
            (!Probe[wcslen(Store)] || Probe[wcslen(Store)] == L'\\'))
        {
            trace("self-heal: the drive %ls that points to the store is taken away\n", Drive);
            DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_RAW_TARGET_PATH | DDD_EXACT_MATCH_ON_REMOVE, Drive, Probe);
            if (QueryDosDeviceW(Drive, Probe, _countof(Probe)) && !_wcsnicmp(Probe, Store, wcslen(Store)) &&
                (!Probe[wcslen(Store)] || Probe[wcslen(Store)] == L'\\'))
                DefineDosDeviceW(DDD_REMOVE_DEFINITION, Drive, NULL);
        }
    }
    /* junctions in TEMP */
    GetTempPathW(MAX_PATH, Dir);
    _snwprintf(Pattern, MAX_PATH, L"%ls\\nitrojx-*", Dir);
    Handle = FindFirstFileW(Pattern, &Find);
    if (Handle != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Find.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            {
                _snwprintf(Probe, _countof(Probe), L"%ls\\%ls", Dir, Find.cFileName);
                RemoveDirectoryW(Probe);
            }
        } while (FindNextFileW(Handle, &Find));
        FindClose(Handle);
    }
    /* the shortcuts and the class keys of the rows */
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, Dir)))
    {
        _snwprintf(Pattern, MAX_PATH, L"%ls\\NitroAppxRow*.lnk", Dir);
        Handle = FindFirstFileW(Pattern, &Find);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            do
            {
                _snwprintf(Probe, _countof(Probe), L"%ls\\%ls", Dir, Find.cFileName);
                DeleteFileW(Probe);
            } while (FindNextFileW(Handle, &Find));
            FindClose(Handle);
        }
    }
    ClassKeysRemove(NULL);
    ClassExtensionsHeal();
}

/* the item list of shell:AppsFolder\<id> (what a folder window would hold for the item) */
static PIDLIST_ABSOLUTE ItemListOf(PCWSTR Name)
{
    PIDLIST_ABSOLUTE Pidl = NULL;
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (FAILED(SHParseDisplayName(Name, NULL, &Pidl, 0, NULL))) Pidl = NULL;
    if (SUCCEEDED(Init)) CoUninitialize();
    return Pidl;
}

/* an item list made by hand: the folder's own first element of REAL, then one item of the applications folder with these strings (BAD: an item
 * without the strings) */
static PIDLIST_ABSOLUTE ForgedItemList(PIDLIST_ABSOLUTE Real, PCWSTR Id, PCWSTR Lnk, PCWSTR Name, PCWSTR Target, BOOL Bad)
{
    WORD First = *(WORD *)Real, Item;
    SIZE_T Bytes = (wcslen(Id) + wcslen(Lnk) + wcslen(Name) + wcslen(Target) + 4) * sizeof(WCHAR);
    BYTE *Out;

    Item = Bad ? 4 : (WORD)(4 + Bytes);
    Out = CoTaskMemAlloc(First + Item + sizeof(WORD));
    if (!Out) return NULL;
    memset(Out, 0, First + Item + sizeof(WORD));
    memcpy(Out, Real, First);
    *(WORD *)(Out + First) = Item;
    Out[First + 2] = 0x5A;
    if (!Bad)
    {
        BYTE *p = Out + First + 4;
        PCWSTR Parts[4] = { Id, Lnk, Name, Target };
        int i;

        for (i = 0; i < 4; i++) { SIZE_T n = (wcslen(Parts[i]) + 1) * sizeof(WCHAR); memcpy(p, Parts[i], n); p += n; }
    }
    return (PIDLIST_ABSOLUTE)Out;
}

/* starting an item by its item list: ShellExecuteEx with SEE_MASK_IDLIST (Mask) or SEE_MASK_INVOKEIDLIST */
static BOOL ShellStartList(PIDLIST_ABSOLUTE Pidl, ULONG Mask, PCWSTR Parameters, HANDLE *Process, DWORD *Error, DWORD_PTR *InstApp)
{
    SHELLEXECUTEINFOW Info;
    BOOL Ok;
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = Mask | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    Info.lpIDList = Pidl;
    Info.lpParameters = Parameters;
    Info.nShow = SW_HIDE;
    SetLastError(0);
    Ok = ShellExecuteExW(&Info);
    *Error = GetLastError();
    *Process = Info.hProcess;
    *InstApp = (DWORD_PTR)Info.hInstApp;
    if (SUCCEEDED(Init)) CoUninitialize();
    return Ok;
}

/* the start of the item list is refused with either mask: no process, hInstApp 2 */
static void ExpectListRefused(PCWSTR What, PIDLIST_ABSOLUTE Pidl)
{
    static const ULONG Masks[2] = { SEE_MASK_IDLIST, SEE_MASK_INVOKEIDLIST };
    HANDLE Process;
    DWORD Error, m;
    DWORD_PTR InstApp;

    for (m = 0; m < 2; m++)
    {
        BOOL Started = ShellStartList(Pidl, Masks[m], L"/c exit 5", &Process, &Error, &InstApp);

        ok(!Started && !Process && InstApp == 2, "activation: %ls by item list (mask %lx): started %d, process %p, hInstApp %lu, error %lu\n", What, Masks[m], Started, Process, (DWORD)InstApp, Error);
        if (Process) { TerminateProcess(Process, 1); CloseHandle(Process); }
    }
}

/* the start of shell:AppsFolder\Aumid is refused: no process, hInstApp 2 */
static void ExpectRefused(PCWSTR What, PCWSTR Name, BOOL Strict)
{
    HANDLE Process;
    DWORD Error;
    DWORD_PTR InstApp;
    BOOL Started = ShellStart(Name, NULL, &Process, &Error, &InstApp);

    ok(!Started && !Process && InstApp != 42 && (!Strict || InstApp == 2), "activation: %ls: started %d, process %p, hInstApp %lu, error %lu\n", What, Started, Process, (DWORD)InstApp, Error);
    if (Process) { TerminateProcess(Process, 1); CloseHandle(Process); }
}

/* the program that a SYSTEM task runs: starts the application by its name through ShellExecuteEx, and writes what it saw to a file */
static void HandoffChild(const char *AumidA, const char *ResultA)
{
    WCHAR Aumid[MAX_PATH], Result[MAX_PATH], Temp[MAX_PATH + 8];
    HANDLE Process, File;
    DWORD Error, Session = 0, Written;
    DWORD_PTR InstApp;
    BOOL Started;
    char Text[160];

    MultiByteToWideChar(CP_ACP, 0, AumidA, -1, Aumid, MAX_PATH);
    MultiByteToWideChar(CP_ACP, 0, ResultA, -1, Result, MAX_PATH);
    Started = ShellStart(Aumid, L"/c ping -n 40 127.0.0.1 >nul", &Process, &Error, &InstApp);
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    sprintf(Text, "started=%d error=%lu inst=%lu session=%lu\n", Started, Error, (DWORD)InstApp, Session);
    if (Process) CloseHandle(Process);
    wcscpy(Temp, Result);
    wcscat(Temp, L".tmp");
    File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) return;
    WriteFile(File, Text, strlen(Text), &Written, NULL);
    CloseHandle(File);
    MoveFileExW(Temp, Result, MOVEFILE_REPLACE_EXISTING);
}

/* the program of the task in session 0: starts the program of HandoffChild as SYSTEM in the session of the shell (with the token of the
 * winlogon.exe of that session), in the desktop */
static void HandoffLaunch(const char *SessionA, const char *AumidA, const char *ResultA)
{
    WCHAR Exe[MAX_PATH], Command[MAX_PATH * 4], Aumid[MAX_PATH], Result[MAX_PATH], Desktop[] = L"winsta0\\default";
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    HANDLE Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0), Process, Token = NULL, Primary = NULL;
    DWORD Wanted = (DWORD)atoi(SessionA), Session;
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;

    if (Snap == INVALID_HANDLE_VALUE) return;
    if (Process32FirstW(Snap, &Entry))
    {
        do
        {
            if (_wcsicmp(Entry.szExeFile, L"winlogon.exe") || !ProcessIdToSessionId(Entry.th32ProcessID, &Session) || Session != Wanted) continue;
            Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Entry.th32ProcessID);
            if (Process)
            {
                if (OpenProcessToken(Process, TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token)) break;
                CloseHandle(Process);
            }
        } while (Process32NextW(Snap, &Entry));
    }
    CloseHandle(Snap);
    if (!Token) return;
    if (DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
    {
        MultiByteToWideChar(CP_ACP, 0, AumidA, -1, Aumid, MAX_PATH);
        MultiByteToWideChar(CP_ACP, 0, ResultA, -1, Result, MAX_PATH);
        GetModuleFileNameW(NULL, Exe, MAX_PATH);
        _snwprintf(Command, _countof(Command), L"%ls AppxStage handoff %ls %ls", Exe, Aumid, Result);
        Startup.lpDesktop = Desktop;
        Startup.dwFlags = STARTF_USESHOWWINDOW;
        Startup.wShowWindow = SW_HIDE;
        if (CreateProcessAsUserW(Primary, NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
        {
            CloseHandle(Info.hThread);
            CloseHandle(Info.hProcess);
        }
        CloseHandle(Primary);
    }
    CloseHandle(Token);
}

static DWORD RunWait(PWSTR Command, DWORD Timeout)
{
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    DWORD Exit = 0xdead;

    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info)) return 0xbad;
    if (WaitForSingleObject(Info.hProcess, Timeout) == WAIT_OBJECT_0) GetExitCodeProcess(Info.hProcess, &Exit);
    else TerminateProcess(Info.hProcess, 1);
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    return Exit;
}

/* the first Tool.exe: its pid, 0 when none */
static DWORD ToolPid(void)
{
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    HANDLE Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD Pid = 0;

    if (Snap == INVALID_HANDLE_VALUE) return 0;
    if (Process32FirstW(Snap, &Entry))
    {
        do
        {
            if (!_wcsicmp(Entry.szExeFile, L"Tool.exe")) { Pid = Entry.th32ProcessID; break; }
        } while (Process32NextW(Snap, &Entry));
    }
    CloseHandle(Snap);
    return Pid;
}

/* runs this program as SYSTEM, in the desktop session (Interactive) or in session 0, through a task; returns the text the program wrote.
 * While the program runs, the pid of a Tool.exe it started is written to *ToolPidOut. */
static BOOL RunAsSystem(DWORD Session, BOOL Interactive, PCWSTR Aumid, char *Text, DWORD TextSize, DWORD *ToolPidOut)
{
    WCHAR Exe[MAX_PATH], Result[MAX_PATH], Command[MAX_PATH * 4];
    HANDLE File;
    DWORD Tries, Read = 0;
    BOOL Got = FALSE;

    *ToolPidOut = 0;
    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    _snwprintf(Result, _countof(Result), L"%ls\\handoff-%lu.txt", g_dir, Interactive);
    if (wcschr(Exe, L' ') || wcschr(Result, L' ') || wcschr(Aumid, L' ')) { skip("a path with a blank: no task\n"); return FALSE; }
    DeleteFileW(Result);
    /* a task of an earlier run that was cut short must not be there: a leftover runs again at its time */
    wcscpy(Command, L"schtasks.exe /delete /tn NitroHandoff /f");
    RunWait(Command, 30000);
    if (!ArmResult(Result)) { ok(0, "handoff: the marker of the task\n"); return FALSE; }
    _snwprintf(Command, _countof(Command),
               L"schtasks.exe /create /tn NitroHandoff /tr \"%ls AppxStage %ls %ls %ls\" /sc once /sd 01/01/2020 /st 00:00 /ru SYSTEM /f",
               Exe, Interactive ? L"handoff-launch" : L"handoff", Aumid, Result);
    if (Interactive)
    {
        /* the session goes in as the first of the arguments: handoff-launch SESSION AUMID RESULT */
        _snwprintf(Command, _countof(Command),
                   L"schtasks.exe /create /tn NitroHandoff /tr \"%ls AppxStage handoff-launch %lu %ls %ls\" /sc once /sd 01/01/2020 /st 00:00 /ru SYSTEM /f",
                   Exe, Session, Aumid, Result);
    }
    if (RunWait(Command, 30000) != 0) { ok(0, "handoff: the task was not made\n"); DisarmResult(Result); return FALSE; }
    wcscpy(Command, L"schtasks.exe /run /tn NitroHandoff");
    if (RunWait(Command, 30000) != 0) ok(0, "handoff: the task did not run\n");
    /* the task has started: it is not wanted any more, whatever becomes of the run */
    wcscpy(Command, L"schtasks.exe /delete /tn NitroHandoff /f");
    RunWait(Command, 30000);
    for (Tries = 0; Tries < 240 && !Got; Tries++)
    {
        File = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Got = ReadFile(File, Text, TextSize - 1, &Read, NULL) && Read;
            CloseHandle(File);
        }
        else
        {
            if (!*ToolPidOut) *ToolPidOut = ToolPid();
            Sleep(500);
        }
    }
    Text[Got ? Read : 0] = 0;
    if (Got && !*ToolPidOut)
    {
        for (Tries = 0; Tries < 20 && !*ToolPidOut; Tries++) { *ToolPidOut = ToolPid(); if (!*ToolPidOut) Sleep(250); }
    }
    wcscpy(Command, L"schtasks.exe /delete /tn NitroHandoff /f");
    RunWait(Command, 30000);
    DisarmResult(Result);
    return Got;
}

typedef LONG (NTAPI *PFN_StageLowBox)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PVOID, ULONG, HANDLE *);
static UCHAR g_ac_package[] = { 1, 8, 0, 0, 0, 0, 0, 15, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0,
                                4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7, 0, 0, 0 };
/* when set, the clients of PipeClient start from this primary token instead of the token of this program */
static HANDLE g_pipe_base;

/* a client of the shell's pipe: the request as the user of this program with a token made from its own (Kind: 0 as is, 1 low integrity, 2 restricted,
 * 3 restricted to groups the pipe names, 4 an app container), the reply of the shell in *Reply; FALSE when there was none */
static BOOL PipeClient(int Kind, PCWSTR Aumid, PCWSTR Args, BOOL WithTerminator, HRESULT *Reply, DWORD *OpenError)
{
    HANDLE Own = NULL, Imp = NULL, Pipe;
    WCHAR Name[64], Request[1024];
    DWORD Session = 0, Read = 0, Size;
    BOOL Ok = FALSE;

    *Reply = 0;
    *OpenError = 0xffff;
    if (g_pipe_base) Own = g_pipe_base;
    else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Own)) return FALSE;
    if (Kind == 4)
    {
        PFN_StageLowBox pCreate = (PFN_StageLowBox)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
        HANDLE Primary = NULL, Box = NULL;
        LONG Status = -1;

        if (pCreate && DuplicateTokenEx(Own, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
        {
            Status = pCreate(&Box, Primary, TOKEN_ALL_ACCESS, NULL, (PSID)g_ac_package, 0, NULL, 0, NULL);
            CloseHandle(Primary);
        }
        if (Status == 0)
        {
            if (!DuplicateTokenEx(Box, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp)) Imp = NULL;
            CloseHandle(Box);
        }
        if (!g_pipe_base) CloseHandle(Own);
        if (!Imp) return FALSE;
    }
    else
    {
        BOOL Dup = DuplicateTokenEx(Own, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp);

        if (!g_pipe_base) CloseHandle(Own);
        if (!Dup) return FALSE;
    }
    if (Kind == 1)
    {
        PSID Low = NULL;
        TOKEN_MANDATORY_LABEL Label;

        if (!ConvertStringSidToSidW(L"S-1-16-4096", &Low)) { CloseHandle(Imp); return FALSE; }
        Label.Label.Sid = Low;
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        Ok = SetTokenInformation(Imp, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Low));
        LocalFree(Low);
        if (!Ok) { CloseHandle(Imp); return FALSE; }
    }
    else if (Kind == 2 || Kind == 3)
    {
        /* 2: restricted to Everyone, which the pipe's security does not name: the pipe is not opened. 3: restricted to the groups the pipe's
         * security does name (authenticated users, administrators): the pipe is opened, and the shell must see the restriction */
        SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY }, Nt = { SECURITY_NT_AUTHORITY };
        PSID Everyone = NULL, Users = NULL, Admins = NULL;
        SID_AND_ATTRIBUTES Restrict[2];
        HANDLE Restricted = NULL;
        DWORD Count = 1;

        AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone);
        AllocateAndInitializeSid(&Nt, 1, SECURITY_AUTHENTICATED_USER_RID, 0, 0, 0, 0, 0, 0, 0, &Users);
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);
        Restrict[0].Sid = Everyone;
        Restrict[0].Attributes = 0;
        Restrict[1].Attributes = 0;
        if (Kind == 3) { Restrict[0].Sid = Users; Restrict[1].Sid = Admins; Count = 2; }
        Ok = CreateRestrictedToken(Imp, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, Count, Restrict, &Restricted);
        FreeSid(Everyone);
        FreeSid(Users);
        FreeSid(Admins);
        CloseHandle(Imp);
        if (!Ok) return FALSE;
        Imp = Restricted;
        ok(IsTokenRestricted(Imp), "pipe client: the restricted copy is not restricted\n");
    }
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    _snwprintf(Name, _countof(Name), L"\\\\.\\pipe\\NitroShellActivation.%lu", Session);
    Size = (DWORD)(wcslen(Aumid) + 1);
    memcpy(Request, Aumid, Size * sizeof(WCHAR));
    if (WithTerminator)
    {
        wcscpy(Request + Size, Args);
        Size += (DWORD)wcslen(Args) + 1;
    }
    Ok = FALSE;
    if (SetThreadToken(NULL, Imp))
    {
        DWORD Tries;

        /* the shell serves one client at a time and makes the next instance of the pipe after it: a client that comes between waits */
        for (Tries = 0; Tries < 50; Tries++)
        {
            Pipe = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
            if (Pipe != INVALID_HANDLE_VALUE || (GetLastError() != ERROR_PIPE_BUSY && GetLastError() != ERROR_FILE_NOT_FOUND)) break;
            Sleep(100);
        }
        RevertToSelf();
        if (Pipe != INVALID_HANDLE_VALUE)
        {
            DWORD Mode = PIPE_READMODE_MESSAGE;

            SetNamedPipeHandleState(Pipe, &Mode, NULL, NULL);
            *OpenError = 0;
            Ok = TransactNamedPipe(Pipe, Request, Size * sizeof(WCHAR), Reply, sizeof(*Reply), &Read, NULL) && Read == sizeof(*Reply);
            CloseHandle(Pipe);
        }
        else *OpenError = GetLastError();
    }
    CloseHandle(Imp);
    return Ok;
}

/* nothing of the package runs: a Tool.exe that got started would be there for 40 s */
static BOOL NothingStarted(void)
{
    BOOL Found;

    Sleep(1500);
    Found = ToolPid() != 0;
    if (Found) FindToolProcess(TRUE);
    return !Found;
}

static void HandoffRows(PCWSTR Aumid, DWORD ShellPid, DWORD ShellElevated, DWORD ShellLevel, HANDLE StdToken)
{
    static const WCHAR Long[] = L"/c ping -n 40 127.0.0.1 >nul";
    char Text[200];
    DWORD Tool, Elevated, Level, ShellSession = 0, Started, Error, Inst, Session, OpenError;
    HRESULT Reply;
    WCHAR Bare[MAX_PATH], Family[MAX_PATH], Bad[MAX_PATH];
    PWSTR Bang;
    int Kind;
    static const struct { PCWSTR Format; PCWSTR What; } Names[] = {
        { L"%ls!App!More", L"two exclamation marks" },
        { L"%ls", L"no exclamation mark" },
        { L"%ls!", L"an empty application id" },
        { L"!App", L"an empty family" },
        { L"..\\%ls!App", L"a family with a path in it" },
        { L"%ls!..\\App", L"an application id with a path in it" },
        { L"%ls!App\\Tool", L"an application id with a backslash" },
        { L"c:%ls!App", L"a family with a drive" },
        { L"%ls!.App", L"an application id with a leading dot" },
        { L"%ls!App.", L"an application id with a trailing dot" },
        { L"%ls!A*", L"an application id with a wildcard" },
        { L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel", L"the control panel" },
    };
    unsigned i;

    ProcessIdToSessionId(ShellPid, &ShellSession);
    wcscpy(Bare, Aumid + 17);
    wcscpy(Family, Bare);
    Bang = wcschr(Family, L'!');
    if (Bang) *Bang = 0;

    /* SYSTEM in the desktop session: the application starts, with no more than the shell has */
    Started = 0xffff;
    if (RunAsSystem(ShellSession, TRUE, Aumid, Text, sizeof(Text), &Tool))
    {
        Error = Inst = 0xffff; Session = 0xffff;
        sscanf(Text, "started=%lu error=%lu inst=%lu session=%lu", &Started, &Error, &Inst, &Session);
        ok(Started == 1 && Inst == 42, "handoff: SYSTEM in the desktop session: %s", Text);
        ok(Session == ShellSession, "handoff: the caller runs in session %lu, the shell in %lu\n", Session, ShellSession);
        ok(Tool != 0, "handoff: SYSTEM in the desktop session started nothing\n");
        if (Tool)
        {
            ok(ProcessLevel(Tool, &Elevated, &Level), "handoff: the token of the application\n");
            ok(Elevated <= ShellElevated && Level <= ShellLevel, "handoff: the application runs above the shell: elevated %lu level %lx, the shell's %lu %lx\n", Elevated, Level, ShellElevated, ShellLevel);
        }
        FindToolProcess(TRUE);
        Sleep(500);
    }
    /* SYSTEM in session 0 has no shell to ask: refused, nothing starts */
    if (RunAsSystem(0, FALSE, Aumid, Text, sizeof(Text), &Tool))
    {
        Error = Inst = 0xffff; Session = 0xffff; Started = 0xffff;
        sscanf(Text, "started=%lu error=%lu inst=%lu session=%lu", &Started, &Error, &Inst, &Session);
        ok(Session == 0, "handoff: the caller of session 0 runs in session %lu\n", Session);
        ok(Started == 0 && Error == ERROR_ACCESS_DENIED && Inst == SE_ERR_ACCESSDENIED, "handoff: SYSTEM in session 0: %s", Text);
        ok(Tool == 0, "handoff: SYSTEM in session 0 started something\n");
        FindToolProcess(TRUE);
        Sleep(500);
    }

    /* clients of the pipe itself, as the shell's user: the unchanged token is served; a lowered or a restricted copy of it is not (a copy that
     * the pipe's own security turns away at the open is as good as one the shell refuses; one restricted to groups the pipe names must reach
     * the shell, which refuses it) */
    FindToolProcess(TRUE);
    Sleep(500);
    ok(PipeClient(0, Bare, L"/c exit 7", TRUE, &Reply, &OpenError) && Reply == S_OK, "pipe client: own token: reply %lx, open error %lu\n", Reply, OpenError);
    for (i = 0; i < 20 && FindToolProcess(FALSE); i++) Sleep(250);
    for (Kind = 1; Kind <= 3; Kind++)
    {
        static const char *Kinds[] = { "", "low integrity", "restricted to everyone", "restricted to users and administrators" };
        BOOL Replied;

        Reply = 0;
        Replied = PipeClient(Kind, Bare, Long, TRUE, &Reply, &OpenError);
        trace("pipe client: %s: replied %d, reply %lx, open error %lu\n", Kinds[Kind], Replied, Reply, OpenError);
        if (Kind == 3)
            ok(Replied && Reply == E_ACCESSDENIED, "pipe client: %s: reply %lx (open error %lu)\n", Kinds[Kind], Reply, OpenError);
        else
            ok((Replied && Reply == E_ACCESSDENIED) || (!Replied && OpenError == ERROR_ACCESS_DENIED), "pipe client: %s: reply %lx, open error %lu\n", Kinds[Kind], Reply, OpenError);
        ok(NothingStarted(), "pipe client: %s: an application started\n", Kinds[Kind]);
    }
    /* an app container: refused. Whether the security of the pipe turns it away at the open or the shell refuses it after the open is
     * recorded (the trace), either is a refusal */
    {
        BOOL Replied;

        Reply = 0;
        Replied = PipeClient(4, Bare, Long, TRUE, &Reply, &OpenError);
        trace("pipe client: app container: replied %d, reply %lx, open error %lu (%s)\n", Replied, Reply, OpenError,
              Replied ? "refused by the shell" : OpenError == ERROR_ACCESS_DENIED ? "refused by the security of the pipe" : "other");
        ok((Replied && Reply == E_ACCESSDENIED) || (!Replied && OpenError == ERROR_ACCESS_DENIED), "pipe client: app container: replied %d, reply %lx, open error %lu\n", Replied, Reply, OpenError);
        ok(NothingStarted(), "pipe client: an app container started an application\n");
    }
    /* a standard user, in this session or not: the pipe is the shell's of another user, and the client is not elevated: refused */
    if (StdToken)
    {
        BOOL Replied;

        g_pipe_base = StdToken;
        Reply = 0;
        Replied = PipeClient(0, Bare, Long, TRUE, &Reply, &OpenError);
        trace("pipe client: standard user: replied %d, reply %lx, open error %lu\n", Replied, Reply, OpenError);
        ok((Replied && Reply == E_ACCESSDENIED) || (!Replied && OpenError == ERROR_ACCESS_DENIED), "pipe client: standard user: replied %d, reply %lx, open error %lu\n", Replied, Reply, OpenError);
        ok(NothingStarted(), "pipe client: a standard user started an application\n");
        Reply = 0;
        Replied = PipeClient(0, Bare, L"/c exit 7", TRUE, &Reply, &OpenError);
        ok((Replied && Reply == E_ACCESSDENIED) || (!Replied && OpenError == ERROR_ACCESS_DENIED), "pipe client: standard user, a short program: replied %d, reply %lx, open error %lu\n", Replied, Reply, OpenError);
        ok(NothingStarted(), "pipe client: a standard user started an application (short)\n");
        g_pipe_base = NULL;
    }
    else
        skip("no standard user: no pipe client of one\n");
    /* a client of a second session cannot be made here: the guest has one interactive session, and a token cannot be moved to another without
     * SeTcbPrivilege, which the harness's agent does not hold. The pipe is named by the session of the client: the client of another session
     * asks for a pipe of its own session, not this shell's. The session 0 caller above is the one such client there is. */
    /* names that are not a family and an application: refused before anything is looked up, nothing starts */
    for (i = 0; i < _countof(Names); i++)
    {
        _snwprintf(Bad, _countof(Bad), Names[i].Format, Family);
        Reply = 0;
        ok(PipeClient(0, Bad, Long, TRUE, &Reply, &OpenError) && Reply == E_INVALIDARG, "pipe client: %ls (%ls): reply %lx\n", Names[i].What, Bad, Reply);
    }
    Reply = 0;
    ok(PipeClient(0, Bare, L"", FALSE, &Reply, &OpenError) && Reply == E_INVALIDARG, "pipe client: a request without the end of the name: reply %lx\n", Reply);
    ok(NothingStarted(), "pipe client: a bad name started an application\n");
    FindToolProcess(TRUE);
    Sleep(1000);
    /* no task of the hand-off is left behind */
    {
        WCHAR Query[] = L"schtasks.exe /query /tn NitroHandoff";

        ok(RunWait(Query, 30000) != 0, "handoff: the task NitroHandoff is still there\n");
    }
}

/* a staged package that nobody registers is removed by the service once it is older than seven days: the clock goes forward eight days, the
 * service is started again, and the package is gone (the sweep runs a moment after the service runs). The clock goes back in every case. */
static BOOL SetClock(ULONGLONG Value)
{
    FILETIME Ft;
    SYSTEMTIME St;
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
    {
        Privileges.PrivilegeCount = 1;
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, L"SeSystemtimePrivilege", &Privileges.Privileges[0].Luid);
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
        CloseHandle(Token);
    }
    Ft.dwLowDateTime = (DWORD)Value;
    Ft.dwHighDateTime = (DWORD)(Value >> 32);
    return FileTimeToSystemTime(&Ft, &St) && SetSystemTime(&St);
}

static void SweepRow(SC_HANDLE Service, const struct signer *Signer, PWSTR Path)
{
    struct result Staged;
    SERVICE_STATUS Status;
    FILETIME Now;
    ULONGLONG Before, Tick;
    DWORD Base, i, Count = 0;
    BOOL Moved;

    if (!Service) { skip("no service handle: no sweep row\n"); return; }
    Base = RootCount();
    ok(make_package(L"sweep.msix", "CN=Appx stage test signer", "Test.App", "Test.Sweep", 0, Signer, Path), "sweep: package\n");
    Run(NULL, APPXSVC_OP_STAGE, Path, &Staged);
    ok(Staged.begin == 0 && Staged.state == APPXSVC_STATE_COMPLETED, "sweep: stage: begin %lx state %lu error %lu\n", Staged.begin, Staged.state, Staged.error);
    ok(RootCount() == Base + 1, "sweep: the package is not in the root (%lu, was %lu)\n", RootCount(), Base);
    /* a restart now (the package is new) leaves it */
    ControlService(Service, SERVICE_CONTROL_STOP, &Status);
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED; i++) Sleep(100);
    ok(StartIt(Service), "sweep: the service does not start\n");
    Sleep(6000);
    ok(RootCount() == Base + 1, "sweep: a package that was staged a moment ago was swept\n");
    ControlService(Service, SERVICE_CONTROL_STOP, &Status);
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED; i++) Sleep(100);
    /* eight days later */
    GetSystemTimeAsFileTime(&Now);
    Before = ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime;
    Tick = GetTickCount();
    Moved = SetClock(Before + 8ULL * 24 * 3600 * 10000000ULL);
    if (!Moved) skip("sweep: the clock cannot be set: %lu\n", GetLastError());
    else
    {
        ok(StartIt(Service), "sweep: the service does not start after the clock was moved\n");
        for (i = 0; i < 60 && (Count = RootCount()) != Base; i++) Sleep(500);
        SetClock(Before + (ULONGLONG)(GetTickCount() - Tick) * 10000);
        ok(Count == Base, "sweep: the package of eight days ago is still in the root (%lu, was %lu)\n", Count, Base);
        ok(StagingCount() == 0, "sweep: the staging directory is not empty\n");
    }
    ControlService(Service, SERVICE_CONTROL_STOP, &Status);
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED; i++) Sleep(100);
}

/* the folder windows (class CabinetWClass) of the session whose title is the Documents folder's name; Close ends them */
struct folder_windows { WCHAR Title[MAX_PATH]; int Count; BOOL Close; };

static BOOL CALLBACK CountFolderWindow(HWND Window, LPARAM Param)
{
    struct folder_windows *Windows = (struct folder_windows *)Param;
    WCHAR Class[64], Title[MAX_PATH];

    if (!IsWindowVisible(Window) || !GetClassNameW(Window, Class, _countof(Class)) || wcscmp(Class, L"CabinetWClass")) return TRUE;
    if (!GetWindowTextW(Window, Title, _countof(Title)) || _wcsicmp(Title, Windows->Title)) return TRUE;
    Windows->Count++;
    if (Windows->Close) PostMessageW(Window, WM_CLOSE, 0, 0);
    return TRUE;
}

static int DocumentsWindows(BOOL Close)
{
    struct folder_windows Windows = { L"", 0, Close };
    WCHAR Path[MAX_PATH];
    SHFILEINFOW Info;

    if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, Path) != S_OK) return -1;
    if (!SHGetFileInfoW(Path, 0, &Info, sizeof(Info), SHGFI_DISPLAYNAME)) return -1;
    wcscpy(Windows.Title, Info.szDisplayName);
    EnumWindows(CountFolderWindow, (LPARAM)&Windows);
    return Windows.Count;
}

static void ActivationRows(const struct signer *Signer, HANDLE StdToken, PWSTR Path)
{
    WCHAR Full[MAX_PATH], Family[MAX_PATH], Aumid[MAX_PATH], Windir[MAX_PATH], Explorer[MAX_PATH * 2], Cmd[MAX_PATH];
    struct result Admin, Gone;
    HANDLE Program, Process;
    BYTE *Data = NULL;
    DWORD Size = 0, Read = 0, Error, Exit, Elevated, Level, ShellPid = 0, ShellElevated, ShellLevel, Tries;
    DWORD_PTR InstApp;
    HWND Shell = GetShellWindow();
    PWSTR Under, Tail;
    PIDLIST_ABSOLUTE Pidl = NULL;

    GetSystemDirectoryW(Cmd, MAX_PATH);
    wcscat(Cmd, L"\\cmd.exe");
    Program = CreateFileW(Cmd, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (Program != INVALID_HANDLE_VALUE)
    {
        Size = GetFileSize(Program, NULL);
        Data = malloc(Size);
        if (Data && !ReadFile(Program, Data, Size, &Read, NULL)) Read = 0;
        CloseHandle(Program);
    }
    if (!Data || Read != Size) { skip("no program to put in the package\n"); free(Data); return; }
    if (!Shell) { skip("no shell runs in this session: the application of a package is started by an unelevated caller only\n"); free(Data); return; }
    GetWindowThreadProcessId(Shell, &ShellPid);
    ProcessLevel(ShellPid, &ShellElevated, &ShellLevel);

    g_tool_data = Data;
    g_tool_len = Size;
    ok(make_package(L"activate.msix", "CN=Appx stage test signer", NULL, NULL, 0, Signer, Path), "package\n");
    g_tool_data = NULL;
    Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
    ok(Admin.begin == 0 && Admin.state == APPXSVC_STATE_COMPLETED, "activation package: begin %lx state %lu error %lu extended %lx\n", Admin.begin, Admin.state, Admin.error, Admin.extended);
    if (!FirstRootEntry(Full, MAX_PATH)) { free(Data); return; }
    /* "Name_Version_Arch_ResourceId_PublisherId": the family is Name_PublisherId */
    Under = wcschr(Full, L'_');
    Tail = wcsrchr(Full, L'_');
    if (!Under || !Tail) { free(Data); return; }
    wcsncpy(Family, Full, Under - Full);
    Family[Under - Full] = 0;
    wcscat(Family, Tail);
    _snwprintf(Aumid, _countof(Aumid), L"shell:AppsFolder\\%ls!App", Family);

    /* the machine part is done; the user's side reports, and the service's record of the user says "registered" */
    ok(ReportAs(NULL, Full, APPX_REPORT_REGISTERED) == ERROR_SUCCESS, "activation: the report\n");

    /* registered for this user: started, with the caller's token, which is the shell's: no more than the shell has */
    ok(ShellStart(Aumid, L"/c exit 7", &Process, &Error, &InstApp), "activation: registered application: %lu\n", Error);
    ok(InstApp == 42, "activation: registered application: hInstApp %lu\n", (DWORD)InstApp);
    if (Process)
    {
        ok(ProcessLevel(GetProcessId(Process), &Elevated, &Level), "activation: the token of the application\n");
        ok(Elevated <= ShellElevated && Level <= ShellLevel, "activation: the application runs above the shell: elevated %lu level %lx, the shell's %lu %lx\n", Elevated, Level, ShellElevated, ShellLevel);
        Exit = 0xdead;
        if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
        ok(Exit == 7, "activation: exit code %lu\n", Exit);
        CloseHandle(Process);
    }

    /* the same item started by its item list (the default verb of the item in a folder window): the same start, with either mask */
    Pidl = ItemListOf(Aumid);
    ok(Pidl != NULL, "activation: no item list for the registered application\n");
    if (Pidl)
    {
        static const ULONG Masks[2] = { SEE_MASK_IDLIST, SEE_MASK_INVOKEIDLIST };
        DWORD m;

        for (m = 0; m < 2; m++)
        {
            ok(ShellStartList(Pidl, Masks[m], L"/c exit 7", &Process, &Error, &InstApp), "activation: registered application by item list %lu: %lu\n", m, Error);
            ok(InstApp == 42, "activation: registered application by item list %lu: hInstApp %lu\n", m, (DWORD)InstApp);
            if (Process)
            {
                Exit = 0xdead;
                if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
                ok(Exit == 7, "activation: by item list %lu: exit code %lu\n", m, Exit);
                CloseHandle(Process);
            }
        }
    }

    /* a class (SEE_MASK_CLASSNAME) with a command registered for the user does not take the id of a package that has a record: the packaged
     * activation starts it (the program of the package ends with 7, the class command with 5) and its result is final */
    {
        PCWSTR Ext = wcsrchr(Aumid, L'.');

        if (ClassKeysMake(Ext, Cmd))
        {
            ok(ShellStartClass(Aumid, L"NitroAppxRowClass", L"/c exit 7", &Process, &Error, &InstApp), "activation: registered application with a class: %lu\n", Error);
            ok(InstApp == 42, "activation: registered application with a class: hInstApp %lu\n", (DWORD)InstApp);
            if (Process)
            {
                Exit = 0xdead;
                if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
                ok(Exit == 7, "activation: with a class the program of the package did not run: exit code %lu (the class command gives 5)\n", Exit);
                CloseHandle(Process);
            }
            /* SEE_MASK_INVOKEIDLIST with a name and no item list, and the class of the extension of the name registered for the user: the same */
            ok(ShellStartMask(Aumid, L"/c exit 7", SEE_MASK_INVOKEIDLIST, &Process, &Error, &InstApp), "activation: registered application, INVOKEIDLIST without an item list and a class for the extension: %lu\n", Error);
            ok(InstApp == 42, "activation: registered application, INVOKEIDLIST without an item list: hInstApp %lu\n", (DWORD)InstApp);
            if (Process)
            {
                Exit = 0xdead;
                if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
                ok(Exit == 7, "activation: INVOKEIDLIST without an item list: the program of the package did not run: exit code %lu (the class gives 5)\n", Exit);
                CloseHandle(Process);
            }
            ok(ClassKeysRemoveChecked(Ext), "activation: the class keys are still there\n");
        }
        else
        {
            ClassKeysRemove(Ext);
            skip("no class key: %lu\n", GetLastError());
        }
    }

    /* measured on Windows 10 (W5-15): the id behind the folder GUID without "shell:" starts nothing, also for an application that is installed:
     * return 0, error 2, hInstApp 2. With "shell:" in front it starts like shell:AppsFolder\<id> (W5-16) */
    {
        WCHAR Guid[MAX_PATH + 64];

        _snwprintf(Guid, _countof(Guid), L"::{4234D49B-0245-4DF3-B780-3893943456E1}\\%ls", Aumid + 17);
        ExpectRefused(L"a registered package, the folder written as its GUID", Guid, TRUE);
        _snwprintf(Guid, _countof(Guid), L"shell:::{4234D49B-0245-4DF3-B780-3893943456E1}\\%ls", Aumid + 17);
        ok(ShellStart(Guid, L"/c exit 7", &Process, &Error, &InstApp), "activation: a registered package, the folder written as its GUID after shell:: error %lu\n", Error);
        ok(InstApp == 42, "activation: the folder written as its GUID after shell:: hInstApp %lu\n", (DWORD)InstApp);
        if (Process)
        {
            Exit = 0xdead;
            if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
            ok(Exit == 7, "activation: the folder written as its GUID after shell:: exit code %lu\n", Exit);
            CloseHandle(Process);
        }
    }

    /* the package records cannot be read by this caller (the deny entry is for this user only, and taken away again): a shortcut that carries
     * the id and starts a program is no way to start the package; the record that cannot be read is not an absent record */
    {
        WCHAR Link[MAX_PATH];

        ok(MakeAumidLink(L"NitroAppxRowDenied.lnk", Aumid + 17, Cmd, L"/c exit 5", Link), "activation: the shortcut of the row\n");
        if (PackagesReadDenied(TRUE))
        {
            ExpectRefused(L"a caller that cannot read the package records, with a shortcut that carries the id", Aumid, FALSE);
            if (!PackagesReadDenied(FALSE))
            {
                ok(0, "activation: the package records are still denied\n");
                PackagesHealAcl();
            }
        }
        else skip("cannot change the access to the package records: %lu\n", GetLastError());
        ok(DeleteFileW(Link), "activation: the shortcut of the row is still there: %lu\n", GetLastError());
    }

    HandoffRows(Aumid, ShellPid, ShellElevated, ShellLevel, StdToken);

    /* the same through a second explorer.exe, which hands the name on (it drops the arguments: the program runs until it is ended) */
    GetWindowsDirectoryW(Windir, MAX_PATH);
    _snwprintf(Explorer, _countof(Explorer), L"\"%ls\\explorer.exe\" %ls", Windir, Aumid);
    {
        STARTUPINFOW Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Info;

        int Before = DocumentsWindows(FALSE);

        ok(!FindToolProcess(FALSE), "activation: a program of a package runs already\n");
        if (CreateProcessW(NULL, Explorer, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            Exit = 0xdead;
            if (WaitForSingleObject(Info.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Info.hProcess, &Exit);
            ok(Exit == 1, "activation: explorer.exe exit code %lu\n", Exit);
            CloseHandle(Info.hThread);
            CloseHandle(Info.hProcess);
            for (Tries = 0; Tries < 20 && !FindToolProcess(FALSE); Tries++) Sleep(250);
            ok(FindToolProcess(TRUE), "activation: explorer.exe shell:AppsFolder started nothing\n");
            Sleep(1500);
            ok(DocumentsWindows(FALSE) == Before, "activation: explorer.exe, installed name: a folder window opened\n");
        }
        else ok(0, "activation: explorer.exe: %lu\n", GetLastError());
        for (Tries = 0; Tries < 20 && FindToolProcess(FALSE); Tries++) Sleep(250);
    }

    /* an application that is not installed: 2 (not found), no window, nothing started */
    ok(!ShellStart(L"shell:AppsFolder\\Nitro.NoSuchApp_nitrotest0001!App", NULL, &Process, &Error, &InstApp), "activation: unknown name started\n");
    ok(InstApp == 2 && Error == ERROR_FILE_NOT_FOUND && !Process, "activation: unknown name: hInstApp %lu error %lu\n", (DWORD)InstApp, Error);
    if (Process) CloseHandle(Process);
    _snwprintf(Explorer, _countof(Explorer), L"shell:AppsFolder\\%ls!NoSuchId", Family);
    ok(!ShellStart(Explorer, NULL, &Process, &Error, &InstApp), "activation: unknown application of a package started\n");
    ok(InstApp == 2 && !Process, "activation: unknown application of a package: hInstApp %lu\n", (DWORD)InstApp);
    if (Process) CloseHandle(Process);
    /* the same names through explorer.exe: exit code 1 as for a started application, nothing started, and one new window of the Documents
     * folder (measured on Windows 10 22H2, 3 of 3); ShellExecute of the name above opened no window */
    {
        STARTUPINFOW Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Info;
        int Before = DocumentsWindows(FALSE), After = -1, Tries;

        _snwprintf(Explorer, _countof(Explorer), L"\"%ls\\explorer.exe\" shell:AppsFolder\\Nitro.NoSuchApp_nitrotest0001!App", Windir);
        if (CreateProcessW(NULL, Explorer, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            Exit = 0xdead;
            if (WaitForSingleObject(Info.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Info.hProcess, &Exit);
            ok(Exit == 1, "activation: explorer.exe, unknown name: exit code %lu\n", Exit);
            CloseHandle(Info.hThread);
            CloseHandle(Info.hProcess);
            ok(!FindToolProcess(FALSE), "activation: explorer.exe, unknown name: a program runs\n");
            for (Tries = 0; Tries < 40; Tries++)
            {
                After = DocumentsWindows(FALSE);
                if (After > Before) break;
                Sleep(250);
            }
            ok(Before >= 0 && After == Before + 1, "activation: explorer.exe, unknown name: Documents windows before %d after %d\n", Before, After);
            DocumentsWindows(TRUE);
            for (Tries = 0; Tries < 20 && DocumentsWindows(FALSE) > Before; Tries++) Sleep(250);
        }
        else ok(0, "activation: explorer.exe, unknown name: %lu\n", GetLastError());
    }

    /* a package that is registered for another user only: a value the user writes in its own key does not register it */
    Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
    if (StdToken)
    {
        HKEY User;

        g_tool_data = Data;
        g_tool_len = Size;
        ok(make_package(L"activate2.msix", "CN=Appx stage test signer", NULL, NULL, 0, Signer, Path), "package\n");
        g_tool_data = NULL;
        Run(StdToken, APPXSVC_OP_ADD, Path, &Admin);
        if (Admin.begin == 0 && Admin.state == APPXSVC_STATE_COMPLETED && FirstRootEntry(Full, MAX_PATH))
        {
            ok(ReportAs(StdToken, Full, APPX_REPORT_REGISTERED) == ERROR_SUCCESS, "activation: the standard user's report\n");
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Nitro\\Appx\\Registrations", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &User, NULL) == ERROR_SUCCESS)
            {
                RegSetValueExW(User, Full, 0, REG_MULTI_SZ, (const BYTE *)L"\0", 2 * sizeof(WCHAR));
                /* a shortcut that carries the id and starts a program is present (a link is no way to start a package that is not
                 * registered for the caller): the answer is the same as without it */
                {
                    WCHAR Link[MAX_PATH], Cmd[MAX_PATH];

                    GetSystemDirectoryW(Cmd, MAX_PATH);
                    wcscat(Cmd, L"\\cmd.exe");
                    ok(MakeAumidLink(L"NitroAppxRowOtherUser.lnk", Aumid + 17, Cmd, L"/c exit 5", Link), "activation: the shortcut of the row\n");
                    ok(!ShellStart(Aumid, L"/c exit 5", &Process, &Error, &InstApp), "activation: another user's package started\n");
                    ok(InstApp == 2 && !Process, "activation: another user's package: hInstApp %lu error %lu\n", (DWORD)InstApp, Error);
                    if (Process) { TerminateProcess(Process, 1); CloseHandle(Process); }
                    /* SEE_MASK_INVOKEIDLIST with a name and no item list, and a class registered for the extension of the name: nothing starts */
                    {
                        PCWSTR Ext = wcsrchr(Aumid, L'.');

                        if (ClassKeysMake(Ext, Cmd))
                        {
                            ok(!ShellStartMask(Aumid, L"/c exit 5", SEE_MASK_INVOKEIDLIST, &Process, &Error, &InstApp), "activation: another user's package started with INVOKEIDLIST and no item list\n");
                            ok(InstApp == 2 && !Process, "activation: another user's package, INVOKEIDLIST and no item list: hInstApp %lu error %lu\n", (DWORD)InstApp, Error);
                            if (Process) { TerminateProcess(Process, 1); CloseHandle(Process); }
                            ok(ClassKeysRemoveChecked(Ext), "activation: the class keys are still there\n");
                        }
                        else { ClassKeysRemove(Ext); skip("no class key: %lu\n", GetLastError()); }
                    }
                    if (Pidl) ExpectListRefused(L"another user's package with a shortcut that carries the id", Pidl);
                    {
                        WCHAR Guid[MAX_PATH + 64];

                        /* the folder written as its GUID: the same decision (measured start by this string on Windows 10: W5-16; without "shell:" nothing starts: W5-15) */
                        _snwprintf(Guid, _countof(Guid), L"shell:::{4234D49B-0245-4DF3-B780-3893943456E1}\\%ls", Aumid + 17);
                        ExpectRefused(L"another user's package, the folder written as its GUID after shell:", Guid, TRUE);
                        _snwprintf(Guid, _countof(Guid), L"::{4234D49B-0245-4DF3-B780-3893943456E1}\\%ls", Aumid + 17);
                        ExpectRefused(L"another user's package, the folder written as its GUID", Guid, TRUE);
                    }
                    ok(DeleteFileW(Link), "activation: the shortcut of the row is still there: %lu\n", GetLastError());
                }
                RegDeleteValueW(User, Full);
                RegCloseKey(User);
            }
            Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
        }
    }
    else skip("no standard user\n");
    /* after the removal nothing is left to start. A shortcut that carries the id and points to a program that EXISTS below the package store
     * (what the service writes: the absolute path, drive letter first; its stale links are the same) is not a way to start it, in whatever
     * form its path is written. The control: the same shortcut to a program outside the store starts. */
    {
        WCHAR Link[MAX_PATH], Pf[MAX_PATH], Dir[MAX_PATH], Program[MAX_PATH], Target[MAX_PATH * 2], Short[MAX_PATH];
        WCHAR Junction[MAX_PATH], Letter[4] = L"";
        BOOL HaveProgram = FALSE, HaveJunction = FALSE, Made = FALSE;
        int Form;

        ok(!ShellStart(Aumid, NULL, &Process, &Error, &InstApp), "activation: a removed package started\n");
        if (Process) { TerminateProcess(Process, 1); CloseHandle(Process); }
        if (!GetEnvironmentVariableW(L"ProgramFiles", Pf, MAX_PATH)) wcscpy(Pf, L"C:\\Program Files");
        _snwprintf(Dir, MAX_PATH, L"%ls\\WindowsApps\\%ls", Pf, Full);
        _snwprintf(Program, MAX_PATH, L"%ls\\Tool.exe", Dir);
        /* the remove runs whatever the make did (it may have made the directory and failed to copy) */
        Made = TRUE;
        HaveProgram = StoreProgramTask(L"make", Full) && GetFileAttributesW(Program) != INVALID_FILE_ATTRIBUTES;
        if (!HaveProgram) ok(0, "activation: no program below the package store for the rows (a SYSTEM task did not make it)\n");
        else
        {
            /* control: a shortcut of a family without a record starts its program */
            ok(MakeAumidLink(L"NitroAppxRowRemoved.lnk", Aumid + 17, Cmd, L"/c exit 5", Link), "activation: the control shortcut\n");
            ok(ShellStart(Aumid, NULL, &Process, &Error, &InstApp), "activation: the control shortcut of a removed package did not start: %lu\n", Error);
            if (Process)
            {
                Exit = 0xdead;
                if (WaitForSingleObject(Process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(Process, &Exit);
                ok(Exit == 5, "activation: the control shortcut: exit code %lu\n", Exit);
                CloseHandle(Process);
            }
            ok(DeleteFileW(Link), "activation: the control shortcut is still there: %lu\n", GetLastError());
            /* a drive letter for the store (a substitution) and a junction to the package directory, for the forms that need them */
            for (Form = 'Z'; Form >= 'S'; Form--)
            {
                WCHAR Drive[3] = { (WCHAR)Form, L':', 0 }, Store[MAX_PATH], Probe[MAX_PATH];

                if (GetFileAttributesW(Drive) != INVALID_FILE_ATTRIBUTES || QueryDosDeviceW(Drive, Probe, MAX_PATH)) continue;
                _snwprintf(Store, MAX_PATH, L"\\??\\%ls\\WindowsApps", Pf);
                if (DefineDosDeviceW(0, Drive, Store)) { wcscpy(Letter, Drive); break; }
            }
            GetTempPathW(MAX_PATH, Junction);
            _snwprintf(Junction + wcslen(Junction), 64, L"nitrojx-%lx", GetTickCount());
            HaveJunction = MakeStoreJunction(Junction, Dir);
            GetShortPathNameW(Program, Short, MAX_PATH);
            for (Form = 0; Form < 10; Form++)
            {
                PCWSTR What = NULL;
                BOOL Skip = FALSE;
                int k;

                switch (Form)
                {
                    case 0: What = L"the plain path"; wcscpy(Target, Program); break;
                    case 1: What = L"an environment string"; _snwprintf(Target, _countof(Target), L"%%ProgramFiles%%\\WindowsApps\\%ls\\Tool.exe", Full); break;
                    case 2: What = L"the extended-length prefix"; _snwprintf(Target, _countof(Target), L"\\\\?\\%ls", Program); break;
                    case 3: What = L"dot-dot"; _snwprintf(Target, _countof(Target), L"%ls\\WindowsApps\\%ls\\..\\%ls\\Tool.exe", Pf, Full, Full); break;
                    case 4: What = L"forward slashes"; wcscpy(Target, Program); for (k = 0; Target[k]; k++) if (Target[k] == L'\\') Target[k] = L'/'; break;
                    case 5: What = L"a substituted drive"; if (!Letter[0]) Skip = TRUE; else _snwprintf(Target, _countof(Target), L"%ls\\%ls\\Tool.exe", Letter, Full); break;
                    case 6: What = L"a junction to the package directory"; if (!HaveJunction) Skip = TRUE; else _snwprintf(Target, _countof(Target), L"%ls\\Tool.exe", Junction); break;
                    case 7:
                        What = L"a UNC path of the local volume";
                        _snwprintf(Target, _countof(Target), L"\\\\localhost\\%lc$%ls\\WindowsApps\\%ls\\Tool.exe", Pf[0], Pf + 2, Full);
                        if (GetFileAttributesW(Target) == INVALID_FILE_ATTRIBUTES) Skip = TRUE;
                        break;
                    case 8: What = L"the short name"; if (!Short[0] || !_wcsicmp(Short, Program)) Skip = TRUE; else wcscpy(Target, Short); break;
                    default: What = L"mixed case"; _snwprintf(Target, _countof(Target), L"%ls\\WINDOWSAPPS\\%ls\\TOOL.EXE", Pf, Full); break;
                }
                if (Skip) { skip("no row for %ls on this machine\n", What); continue; }
                ok(MakeAumidLink(L"NitroAppxRowRemoved.lnk", Aumid + 17, Target, L"/c exit 5", Link), "activation: the shortcut of the row (%ls)\n", What);
                ExpectRefused(What, Aumid, TRUE);
                ok(DeleteFileW(Link), "activation: the shortcut of the row (%ls) is still there: %lu\n", What, GetLastError());
            }
            /* the same by item list: the shortcut to the program below the store is present, and so is a file named like the id in the current
             * directory (an item list is never a file name) */
            if (Pidl)
            {
                WCHAR Here[MAX_PATH], Old[MAX_PATH], Named[MAX_PATH], NamedExe[MAX_PATH];
                PIDLIST_ABSOLUTE Forged;

                ok(MakeAumidLink(L"NitroAppxRowRemoved.lnk", Aumid + 17, Program, L"/c exit 5", Link), "activation: the shortcut of the item list row\n");
                ExpectListRefused(L"a removed package with a shortcut to a program below the store", Pidl);
                GetCurrentDirectoryW(MAX_PATH, Old);
                wcscpy(Here, g_dir);
                _snwprintf(Named, MAX_PATH, L"%ls\\%ls", Here, Aumid + 17);
                _snwprintf(NamedExe, MAX_PATH, L"%ls.exe", Named);
                if (CopyFileW(Cmd, Named, FALSE) && CopyFileW(Cmd, NamedExe, FALSE) && SetCurrentDirectoryW(Here))
                    ExpectListRefused(L"a removed package with a program named like its id in the current directory", Pidl);
                else ok(0, "activation: no program named like the id in the current directory: %lu\n", GetLastError());
                SetCurrentDirectoryW(Old);
                DeleteFileW(Named);
                DeleteFileW(NamedExe);
                /* the same list under another root: [My Computer][applications folder][item], and the list that SHParseDisplayName gives for the
                 * ::{My Computer}\\::{applications folder} form with the item of the folder added (the parse of the form with the id fails: the id of
                 * this row belongs to the REMOVED package, which the folder's parse does not accept; the row said nothing about that until it was
                 * made to fail), with the file named like the id still in the current directory: still an item of the folder, never a file name */
                {
                    PIDLIST_ABSOLUTE MyComputer = NULL, Rooted = NULL, Parsed;
                    WCHAR Form[MAX_PATH + 96];

                    if (CopyFileW(Cmd, Named, FALSE) && CopyFileW(Cmd, NamedExe, FALSE) && SetCurrentDirectoryW(Here))
                    {
                        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &MyComputer)) && MyComputer)
                            Rooted = ILCombine(MyComputer, Pidl);
                        if (Rooted) ExpectListRefused(L"the item list rooted at My Computer, with a program named like the id in the current directory", Rooted);
                        else ok(0, "activation: no item list rooted at My Computer\n");
                        _snwprintf(Form, _countof(Form), L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\::{4234D49B-0245-4DF3-B780-3893943456E1}");
                        Parsed = ItemListOf(Form);
                        if (Parsed)
                        {
                            PIDLIST_ABSOLUTE Joined = ILCombine(Parsed, ILFindLastID(Pidl));

                            if (Joined) { ExpectListRefused(L"the item list parsed from the My Computer form with the item of the folder added, with a program named like the id in the current directory", Joined); ILFree(Joined); }
                            else ok(0, "activation: no item list of %ls and the item of the folder\n", Form);
                            CoTaskMemFree(Parsed);
                        }
                        else ok(0, "activation: no item list parsed from %ls\n", Form);
                        SetCurrentDirectoryW(Old);
                        DeleteFileW(Named);
                        DeleteFileW(NamedExe);
                    }
                    else ok(0, "activation: no program named like the id in the current directory: %lu\n", GetLastError());
                    if (Rooted) ILFree(Rooted);
                    if (MyComputer) ILFree(MyComputer);
                }
                /* a list that reaches the folder WITHOUT its item: a read-only directory whose desktop.ini names the folder's class binds to the
                 * folder through the file-system folder. The parse of "<directory>\\<id>" gives this list only for an id that the folder accepts
                 * (a listed one); the id of this row belongs to the REMOVED package, which the folder's parse refuses, so the list is made by hand: the
                 * parsed directory and the item of the folder. With a file named like the id in the current directory it is still the item of the
                 * folder (here refused like the same item by id), never a file name */
                {
                    WCHAR Dir[MAX_PATH], Ini[MAX_PATH];
                    PIDLIST_ABSOLUTE DirList, Joined;

                    JunctionDirPath(Dir, Ini);
                    if (CopyFileW(Cmd, Named, FALSE) && CopyFileW(Cmd, NamedExe, FALSE) && SetCurrentDirectoryW(Here) && JunctionDirMake())
                    {
                        DirList = ItemListOf(Dir);
                        Joined = DirList ? ILCombine(DirList, ILFindLastID(Pidl)) : NULL;
                        /* the row proves nothing unless the directory really binds to the applications folder: its parent is that folder */
                        if (Joined) ok(ParentIsAppsFolder(Joined), "activation: the parent of the item list through %ls is not the applications folder\n", Dir);
                        if (Joined) ExpectListRefused(L"the item list of a read-only directory that names the folder's class and the item of the folder, with a program named like the id in the current directory", Joined);
                        else ok(0, "activation: no item list of %ls and the item of the folder\n", Dir);
                        if (Joined) ILFree(Joined);
                        if (DirList) CoTaskMemFree(DirList);
                    }
                    else ok(0, "activation: no directory that names the folder's class, or no program named like the id: %lu\n", GetLastError());
                    SetCurrentDirectoryW(Old);
                    JunctionDirRemove();
                    ok(GetFileAttributesW(Dir) == INVALID_FILE_ATTRIBUTES, "activation: the directory %ls is still there\n", Dir);
                    DeleteFileW(Named);
                    DeleteFileW(NamedExe);
                }
                /* a forged item of the folder carries the id and strings of its own: only the id is read, and it goes to the same decision */
                Forged = ForgedItemList(Pidl, Aumid + 17, Link, L"Forged", Cmd, FALSE);
                if (Forged) { ExpectListRefused(L"a forged item with the shortcut and the program in its strings", Forged); CoTaskMemFree(Forged); }
                Forged = ForgedItemList(Pidl, Aumid + 17, L"", L"", L"", TRUE);
                if (Forged) { ExpectListRefused(L"a forged item without strings", Forged); CoTaskMemFree(Forged); }
                DeleteFileW(Link);
            }
            if (Letter[0]) { WCHAR Gone[MAX_PATH]; DefineDosDeviceW(DDD_REMOVE_DEFINITION, Letter, NULL); ok(!QueryDosDeviceW(Letter, Gone, MAX_PATH), "activation: the drive %ls is still substituted\n", Letter); }
            if (HaveJunction) ok(RemoveDirectoryW(Junction), "activation: the junction %ls is still there: %lu\n", Junction, GetLastError());
        }
        if (Made)
        {
            ok(StoreProgramTask(L"remove", Full), "activation: the program below the package store could not be taken away\n");
            ok(GetFileAttributesW(Dir) == INVALID_FILE_ATTRIBUTES, "activation: the directory %ls below the store is still there\n", Dir);
        }
    }
    if (Pidl) CoTaskMemFree(Pidl);
    free(Data);
}

START_TEST(AppxStage)
{
    HMODULE Mssign = LoadLibraryW(L"mssign32.dll");
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service = NULL;
    struct signer Good, Eku, Untrusted, Ev;
    WCHAR Path[MAX_PATH], Std[32] = L"", Other[MAX_PATH];
    struct result Admin, User, R;
    HANDLE StdToken;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    SERVICE_STATUS ServiceStatus;
    DWORD i;
    BOOL Have;
    char **argv;

    /* the program of a task: starts the application, writes what it saw (HandoffRows) */
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 5 && !strcmp(argv[2], "handoff"))
    {
        WCHAR Result[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Result, MAX_PATH);
        if (ResultArmed(Result)) HandoffChild(argv[3], argv[4]);
        return;
    }
    if (argc >= 6 && !strcmp(argv[2], "store"))
    {
        WCHAR What[16], Full[MAX_PATH], Result[MAX_PATH];
        HANDLE File;
        DWORD Written;
        BOOL Done;

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, What, 16);
        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Full, MAX_PATH);
        MultiByteToWideChar(CP_ACP, 0, argv[5], -1, Result, MAX_PATH);
        /* only when the caller has made the (empty) result file: a task that is left and runs later finds nothing and does nothing */
        File = CreateFileW(Result, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (File == INVALID_HANDLE_VALUE) return;
        if (GetFileSize(File, NULL) != 0) { CloseHandle(File); return; }
        Done = StoreProgramDo(What, Full);
        WriteFile(File, Done ? "1" : "0", 1, &Written, NULL);
        CloseHandle(File);
        return;
    }
    if (argc >= 6 && !strcmp(argv[2], "handoff-launch"))
    {
        WCHAR Result[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[5], -1, Result, MAX_PATH);
        if (ResultArmed(Result)) HandoffLaunch(argv[3], argv[4], argv[5]);
        return;
    }
    pSignerSign = Mssign ? (PFN_SignerSign)GetProcAddress(Mssign, "SignerSign") : NULL;
    if (!pSignerSign || !Manager)
    {
        skip("no mssign32 or no service manager\n");
        return;
    }
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP);
    ok(Service != NULL, "OpenService: %lu\n", GetLastError());
    if (!Service) return;
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));

    /* a directory everybody reads, new for every run */
    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 64, L"appxstage-%lx", GetTickCount());
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;WD)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL);
    ok(CreateDirectoryW(g_dir, &Sa), "CreateDirectory(%ls): %lu\n", g_dir, GetLastError());
    LocalFree(Sa.lpSecurityDescriptor);

    Have = make_signer(&Good, L"CN=Appx stage test signer", FALSE, TRUE);
    ok(Have, "no certificate: %lu\n", GetLastError());
    if (!Have) return;
    ok(make_signer(&Eku, L"CN=Appx stage test server auth", TRUE, TRUE), "no EKU certificate: %lu\n", GetLastError());
    ok(make_signer(&Untrusted, L"CN=Appx stage test untrusted", FALSE, FALSE), "no untrusted certificate: %lu\n", GetLastError());
    ok(StartIt(Service), "the service did not start: %lu\n", GetLastError());
    {
        /* a run that was killed may have left a staged package of this test's own families (g_OwnFamilies): Remove those, and only those, so
         * that every row starts from a root without a package of the test; a package that the test did not stage is not touched */
        WCHAR Left[MAX_PATH];
        struct result Gone;
        DWORD Tries;

        for (Tries = 0; Tries < 8 && FirstRootEntry(Left, MAX_PATH); Tries++) Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Left, &Gone);
    }
    /* and what an earlier run left that is not a package: the deny entry on the package records, a directory below the store, the task,
     * a drive letter, a junction, the shortcuts and class keys of the rows */
    SelfHeal();
    StdToken = LogonStandardUser(Std, _countof(Std));
    if (!StdToken) skip("no standard user: %lu\n", GetLastError());

    /* a good package: the table is accepted, the rest is not there yet; the standard user may install too */
    ok(make_package(L"good.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
    ExpectAdded("good (administrator)", NULL, &Admin);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &User);
        ExpectAdded("good (standard user)", StdToken, &User);
    }
    TieRows();
    ServiceRows(&Good, StdToken, Path);
    ActivationRows(&Good, StdToken, Path);
    PublisherRows();
    /* an extended-validation shaped publisher (made up): keys written as OID.<dotted>; the manifest's Publisher is the signer's subject in
     * the direction of APPX_PUBLISHER_STRING_IS_REVERSE; the other direction and another case are refused (measured: 0x80073CF0) */
    if (make_signer(&Ev, L"C=XX, OID.1.3.6.1.4.1.311.60.2.1.2=Examplestate, OID.1.3.6.1.4.1.311.60.2.1.3=XX, OID.2.5.4.15=Private Organization, "
                         L"SERIALNUMBER=000000001, CN=Example Corp Ltd", FALSE, TRUE))
    {
        ok(make_package(L"ev.msix", EV_ACCEPTED("XX"), NULL, NULL, 0, &Ev, Path), "package\n");
        Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
        ok(Admin.begin == 0 && Admin.state == APPXSVC_STATE_COMPLETED, "an extended-validation shaped publisher: begin %lx state %lu error %lu extended %lx\n", Admin.begin, Admin.state, Admin.error, Admin.extended);
        ok(RootCount() == 1, "an extended-validation shaped publisher: %lu items in the package root\n", RootCount());
        {
            WCHAR Full[MAX_PATH];
            struct result Gone;

            if (FirstRootEntry(Full, MAX_PATH)) Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
        }
        ok(RootCount() == 0, "an extended-validation shaped publisher: %lu items left after the remove\n", RootCount());
        ok(make_package(L"ev2.msix", EV_ACCEPTED("YY"), NULL, NULL, 0, &Ev, Path), "package\n");
        Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
        Expect("an extended-validation shaped publisher that is not the signer's", &Admin, 0, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
        ok(make_package(L"ev3.msix", EV_REFUSED("XX"), NULL, NULL, 0, &Ev, Path), "package\n");
        Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
        Expect("an extended-validation shaped publisher in the reversed order", &Admin, 0, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
        ok(make_package(L"ev4.msix", EV_ACCEPTED_CASE(), NULL, NULL, 0, &Ev, Path), "package\n");
        Run(NULL, APPXSVC_OP_ADD, Path, &Admin);
        Expect("an extended-validation shaped publisher with a value in another case", &Admin, 0, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
        free_signer(&Ev);
    }
    else ok(0, "no EV-shaped certificate: %lu\n", GetLastError());

    /* The client died between the two parts: the machine part stands (the key is State 4, the files are held), nothing user-side was
     * written; the per-logon function of the same user (the export appxlogon.exe calls) finishes it, and the key is State 1 */
    ok(make_package(L"died.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    {
        WCHAR Full[MAX_PATH];
        APPXSVC_KEY Key;
        HMODULE Client = LoadLibraryW(L"appxdeploymentclient.dll");
        DWORD (WINAPI *Logon)(void) = Client ? (DWORD (WINAPI *)(void))GetProcAddress(Client, "AppxLogonSync") : NULL;

        ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED && FirstRootEntry(Full, MAX_PATH), "client died: the add: begin %lx state %lu\n", R.begin, R.state);
        ok(KeyNamed(NULL, Full, &Key) == ERROR_SUCCESS && Key.State == 4, "client died: the key is not State 4 (%lu)\n", Key.State);
        ok(Logon != NULL, "client died: AppxLogonSync is not exported by the client (%lu)\n", GetLastError());
        if (Logon)
        {
            DWORD Error = Logon();

            ok(Error == ERROR_SUCCESS, "client died: the per-logon function: %lu\n", Error);
            ok(KeyNamed(NULL, Full, &Key) == ERROR_SUCCESS && Key.State == 1, "client died: the logon function did not finish the registration (State %lu)\n", Key.State);
        }
        Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &R);
        ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "client died: remove: begin %lx state %lu\n", R.begin, R.state);
        ok(RootCount() == 0, "client died: %lu items are left in the root\n", RootCount());
        if (Client) FreeLibrary(Client);
    }

    /* The service opens the source ITSELF and judges the opened file against the caller's identification token: a file the
     * caller cannot read is refused with the code the caller's own open gave, whatever the path says */
    ok(make_package(L"private.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
    ok(ProtectFile(Path, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)"), "protect: %lu\n", GetLastError());
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ExpectAdded("a file only administrators read (administrator)", NULL, &R);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("a file only administrators read (standard user)", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HR_ACCESS_DENIED);
    }
    {
        /* readable only through a group that is deny-only in the caller's token */
        HANDLE Denied = ImpersonationAt(0, TRUE);

        if (Denied)
        {
            Run(Denied, APPXSVC_OP_ADD, Path, &R);
            Expect("readable only through a deny-only group", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HR_ACCESS_DENIED);
            CloseHandle(Denied);
        }
        else skip("no token with Administrators denied only\n");
    }
    {
        /* the mandatory label: a Medium caller does not read a file marked no-read-up at High, and does read one at Medium */
        HANDLE Medium = ImpersonationAt(SECURITY_MANDATORY_MEDIUM_RID, FALSE);
        DWORD Error;

        ok(make_package(L"label.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
        Error = LabelFile(Path, L"S:(ML;;NR;;;HI)");
        if (Error || !Medium) skip("cannot label the file (%lu) or lower a token\n", Error);
        else
        {
            {
                /* does the system's AccessCheck honour the label by itself? (the service compares the label explicitly either way) */
                BYTE Buffer[2048];
                DWORD Needed = 0, Granted = 0, PrivLength = sizeof(PRIVILEGE_SET);
                PRIVILEGE_SET Priv;
                BOOL Allowed = FALSE;
                GENERIC_MAPPING Map = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
                HANDLE Query = NULL;

                if (GetFileSecurityW(Path, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                     (PSECURITY_DESCRIPTOR)Buffer, sizeof(Buffer), &Needed) &&
                    DuplicateTokenEx(Medium, MAXIMUM_ALLOWED, NULL, SecurityIdentification, TokenImpersonation, &Query))
                {
                    BOOL Called = AccessCheck((PSECURITY_DESCRIPTOR)Buffer, Query, FILE_GENERIC_READ, &Map, &Priv, &PrivLength, &Granted, &Allowed);

                    trace("AccessCheck alone, identification token at Medium, file no-read-up at High: call %d, allowed %d, granted %lx\n", Called, Allowed, Granted);
                    CloseHandle(Query);
                }
                else trace("the AccessCheck probe could not be set up: %lu\n", GetLastError());
            }
            Run(Medium, APPXSVC_OP_ADD, Path, &R);
            Expect("a Medium caller, a file no-read-up at High", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HR_ACCESS_DENIED);
            ok(LabelFile(Path, L"S:(ML;;NR;;;ME)") == ERROR_SUCCESS, "relabel\n");
            Run(Medium, APPXSVC_OP_ADD, Path, &R);
            ExpectAdded("a Medium caller, a file no-read-up at Medium", Medium, &R);
        }
        if (Medium) CloseHandle(Medium);
    }
    {
        /* a caller that keeps the file open for writing cannot park the service: the open is retried for a bounded time, then
         * refused, and the next operation runs */
        HANDLE Held;
        DWORD Start;

        ok(make_package(L"held.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
        Held = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        ok(Held != INVALID_HANDLE_VALUE, "open for writing: %lu\n", GetLastError());
        Start = GetTickCount();
        Run(NULL, APPXSVC_OP_ADD, Path, &R);
        Expect("a file held open for writing", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION));
        ok(GetTickCount() - Start < 30000, "the refusal took %lu ms\n", GetTickCount() - Start);
        CloseHandle(Held);
        Run(NULL, APPXSVC_OP_ADD, Path, &R);
        ExpectAdded("the same file after the caller let go", NULL, &R);
    }


    /* The source on another volume. The SYSTEM open skips the descriptor of the volume device, so the service checks the caller against it
     * too (security review M2): a drive that a virtual CD-ROM mounted for one user is not a source for another user; a drive that grants
     * access, an ordinary volume and a FAT volume are sources for everybody who can read the file (M3, VERIFY ON ORACLE for Windows). */
    {
        HANDLE Disk = NULL;
        WCHAR Image[MAX_PATH], Drive, Source[MAX_PATH];
        PSECURITY_DESCRIPTOR Everybody = NULL;

        ok(make_package(L"iso.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
        Drive = MountPackage(Path, NULL, &Disk, Image);
        if (!Drive) skip("cannot mount an image as a virtual CD-ROM: %lu\n", GetLastError());
        else
        {
            _snwprintf(Source, MAX_PATH, L"%c:\\%hs", Drive, ISO_NAME);
            Run(NULL, APPXSVC_OP_ADD, Source, &R);
            ExpectAdded("a package on a mounted ISO (the user who mounted it)", NULL, &R);
            if (StdToken)
            {
                Run(StdToken, APPXSVC_OP_ADD, Source, &R);
                Expect("a package on another user's mounted ISO", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HR_ACCESS_DENIED);
            }
            UnmountPackage(Disk, Image);
        }
        if (Drive && StdToken &&
            ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &Everybody, NULL))
        {
            Drive = MountPackage(Path, Everybody, &Disk, Image);
            if (Drive)
            {
                _snwprintf(Source, MAX_PATH, L"%c:\\%hs", Drive, ISO_NAME);
                Run(StdToken, APPXSVC_OP_ADD, Source, &R);
                ExpectAdded("a package on a mounted ISO whose drive grants access (standard user)", StdToken, &R);
                UnmountPackage(Disk, Image);
            }
            else skip("cannot mount the second image: %lu\n", GetLastError());
            LocalFree(Everybody);
        }
        Drive = FatDrive();
        if (!Drive) skip("no FAT volume on this machine\n");
        else
        {
            ok(make_package(L"fat.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path), "package\n");
            _snwprintf(Source, MAX_PATH, L"%c:\\appxstage-fat.msix", Drive);
            ok(CopyFileW(Path, Source, FALSE), "copy to %ls: %lu\n", Source, GetLastError());
            Run(NULL, APPXSVC_OP_ADD, Source, &R);
            ExpectAdded("a package on a FAT volume (administrator)", NULL, &R);
            if (StdToken)
            {
                Run(StdToken, APPXSVC_OP_ADD, Source, &R);
                ExpectAdded("a package on a FAT volume (standard user)", StdToken, &R);
            }
            DeleteFileW(Source);
        }
    }
    {
        /* a junction under the caller's directory that leads to \Device\NamedPipe, and a pipe server of the caller's behind it: the open the
         * service makes as SYSTEM must give that server no identity above anonymous (security review M1), and the deploy is refused */
        WCHAR Junction[MAX_PATH], Source[MAX_PATH];
        struct pipe_spy Spy;

        _snwprintf(Junction, MAX_PATH, L"%ls\\junction", g_dir);
        _snwprintf(Source, MAX_PATH, L"%ls\\appxjunction", Junction);
        if (!CreateDirectoryW(Junction, NULL) || !MakeJunction(Junction, L"\\Device\\NamedPipe"))
            skip("no junction: %lu\n", GetLastError());
        else if (!SpyStart(&Spy, L"\\\\.\\pipe\\appxjunction"))
            skip("no pipe: %lu\n", GetLastError());
        else
        {
            Run(NULL, APPXSVC_OP_ADD, Source, &R);
            Expect("a junction to the pipe device", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_INVALID_REPARSE_DATA));
            SpyStop(&Spy);
            trace("junction to \\Device\\NamedPipe: the pipe server was %s, impersonation level %ld\n", Spy.connected ? "opened" : "not opened", Spy.level);
            ok(Spy.level <= (LONG)SecurityAnonymous, "the pipe server behind a junction got impersonation level %ld (anonymous is %d)\n", Spy.level, SecurityAnonymous);
        }
        RemoveDirectoryW(Junction);
    }


    {
        /* a process that squats the service's endpoint before the service runs sees the client connect: it must see no more than the
         * identification level, so it cannot act as the caller. The binding is built as the client DLL builds its own (bind_service in
         * appxdeploymentclient/deploy.c: RPC_C_IMP_LEVEL_IDENTIFY, static identity tracking); the client itself cannot be used here, it starts
         * the service before it binds */
        struct pipe_spy Spy;
        RPC_WSTR String = NULL;
        RPC_BINDING_HANDLE Binding = NULL;
        RPC_SECURITY_QOS Qos;
        APPXSVC_REQUEST Request = { APPXSVC_OP_ADD, 0, (WCHAR *)L"C:\\x.msix" };
        GUID Id;
        DWORD Extended = 0, Error = 0;

        ControlService(Service, SERVICE_CONTROL_STOP, &ServiceStatus);
        for (i = 0; i < 100; i++)
        {
            if (QueryServiceStatus(Service, &ServiceStatus) && ServiceStatus.dwCurrentState == SERVICE_STOPPED) break;
            Sleep(100);
        }
        if (!SpyStart(&Spy, L"\\\\.\\pipe\\lrpc\\appxsvc")) skip("cannot squat the endpoint: %lu\n", GetLastError());
        else
        {
            if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"appxsvc", NULL, &String) == RPC_S_OK &&
                RpcBindingFromStringBindingW(String, &Binding) == RPC_S_OK)
            {
                memset(&Qos, 0, sizeof(Qos));
                Qos.Version = RPC_C_SECURITY_QOS_VERSION;
                Qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
                Qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
                Qos.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
                if (RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_AUTHN_WINNT, NULL, 0, &Qos) == RPC_S_OK)
                {
                    RpcTryExcept
                    {
                        Error = AppxBegin(Binding, &Request, &Id, &Extended);
                    }
                    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
                    {
                        Error = RpcExceptionCode();
                    }
                    RpcEndExcept
                }
                RpcBindingFree(&Binding);
            }
            if (String) RpcStringFreeW(&String);
            SpyStop(&Spy);
            trace("squatting endpoint: the client %s, impersonation level %ld, its call returned %lu\n", Spy.connected ? "connected" : "did not connect", Spy.level, Error);
            ok(Spy.connected, "the client never reached the squatting server\n");
            ok(Spy.level <= (LONG)SecurityIdentification, "a squatting server got impersonation level %ld (identification is %d)\n", Spy.level, SecurityIdentification);
        }
        ok(StartIt(Service), "the service did not start again: %lu\n", GetLastError());
    }

    /* the signature: unsigned, a root nobody trusts, a certificate that is no code signing certificate */
    make_package(L"unsigned.msix", "CN=Appx stage test signer", NULL, NULL, 0, NULL, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("unsigned", &R, ERROR_INSTALL_FAILED, 0x800B0100);
    make_package(L"untrusted.msix", "CN=Appx stage test untrusted", NULL, NULL, 0, &Untrusted, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("untrusted root", &R, ERROR_INSTALL_FAILED, 0x800B0109);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("untrusted root (standard user)", &R, ERROR_INSTALL_FAILED, 0x800B0109);
    }
    make_package(L"eku.msix", "CN=Appx stage test server auth", NULL, NULL, 0, &Eku, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("no code signing EKU", &R, ERROR_INSTALL_FAILED, 0x800B0110);
    /* the root removed after the signing: the machine no longer trusts the signer */
    remove_from_root(&Good);
    make_package(L"good2.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Other);
    Run(NULL, APPXSVC_OP_ADD, Other, &R);
    Expect("signer root removed", &R, ERROR_INSTALL_FAILED, 0x800B0109);
    {
        HCERTSTORE Root = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");

        Good.in_root = Root && CertAddCertificateContextToStore(Root, Good.cert, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
        if (Root) CertCloseStore(Root, 0);
    }

    /* the publisher is not the signer's subject */
    make_package(L"publisher.msix", "CN=Somebody else", NULL, NULL, 0, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("publisher differs", &R, 0, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
    ok(R.error == ERROR_INSTALL_OPEN_PACKAGE_FAILED, "publisher differs: error %lu\n", R.error);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("publisher differs (standard user)", &R, 0, HR_GENERIC);
    }

    /* a zip entry that the block map does not list (rows A1): one without a content type is ignored and not extracted, one with a content type is
     * refused with 0x80080205 for an administrator (the generic code for a standard user) */
    make_package(L"unlisted-old.msix", "CN=Appx stage test signer", NULL, NULL, 2, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    {
        WCHAR Full[MAX_PATH], File[MAX_PATH], Root[MAX_PATH];

        ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "an unlisted entry without a content type: begin %lx state %lu error %lu extended %lx\n", R.begin, R.state, R.error, R.extended);
        if (FirstRootEntry(Full, MAX_PATH))
        {
            if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
            _snwprintf(File, MAX_PATH, L"%ls\\WindowsApps\\%ls\\extra.old", Root, Full);
            ok(GetFileAttributesW(File) == INVALID_FILE_ATTRIBUTES, "the unlisted entry was extracted\n");
            _snwprintf(File, MAX_PATH, L"%ls\\WindowsApps\\%ls\\data\\three.bin", Root, Full);
            ok(GetFileAttributesW(File) != INVALID_FILE_ATTRIBUTES, "a listed file is missing\n");
        }
    }
    ExpectAdded("an unlisted entry without a content type", NULL, &R);
    /* a package whose parts are deflated stages, and the staged files hold the inflated bytes (the product build of the zip reader inflates) */
    make_package(L"deflated.msix", "CN=Appx stage test signer", NULL, NULL, 8, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    {
        /* the entry of data/three.bin in the file is deflated (method 8) and smaller than its data */
        HANDLE Pkg = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD PkgSize = Pkg != INVALID_HANDLE_VALUE ? GetFileSize(Pkg, NULL) : 0, PkgRead = 0, At;
        BYTE *PkgData = PkgSize ? malloc(PkgSize) : NULL;
        BOOL Found = FALSE;

        if (PkgData && ReadFile(Pkg, PkgData, PkgSize, &PkgRead, NULL) && PkgRead == PkgSize)
        {
            for (At = 30; At + 14 < PkgSize && !Found; At++)
                if (!memcmp(PkgData + At, "data/three.bin", 14) && !memcmp(PkgData + At - 30, "PK\3\4", 4))
                {
                    DWORD Packed = *(DWORD *)(PkgData + At - 30 + 18);

                    Found = TRUE;
                    ok(PkgData[At - 30 + 8] == 8 && Packed < sizeof(big), "the part is not deflated: method %u, %lu of %lu bytes\n",
                       PkgData[At - 30 + 8], Packed, (DWORD)sizeof(big));
                    trace("deflated part: method %u, %lu bytes packed of %lu\n", PkgData[At - 30 + 8], Packed, (DWORD)sizeof(big));
                }
        }
        ok(Found, "no local header of data/three.bin in the package\n");
        free(PkgData);
        if (Pkg != INVALID_HANDLE_VALUE) CloseHandle(Pkg);
    }
    {
        WCHAR Full[MAX_PATH], File[MAX_PATH], Root[MAX_PATH];
        HANDLE Handle;
        BYTE *Read = malloc(sizeof(big));
        DWORD Got = 0;

        Full[0] = 0;

        ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "deflated parts: begin %lx state %lu error %lu extended %lx\n", R.begin, R.state, R.error, R.extended);
        ok(FirstRootEntry(Full, MAX_PATH) && Read, "deflated parts: no staged package directory\n");
        if (Full[0] && Read)
        {
            if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
            _snwprintf(File, MAX_PATH, L"%ls\\WindowsApps\\%ls\\data\\three.bin", Root, Full);
            Handle = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            ok(Handle != INVALID_HANDLE_VALUE, "the deflated part was not staged: %lu\n", GetLastError());
            if (Handle != INVALID_HANDLE_VALUE)
            {
                ok(ReadFile(Handle, Read, sizeof(big), &Got, NULL) && Got == sizeof(big) && !memcmp(Read, big, sizeof(big)),
                   "the staged file does not hold the inflated bytes (%lu of %lu)\n", Got, (DWORD)sizeof(big));
                trace("staged data/three.bin: %lu bytes, equal to the inflated data: %d\n", Got, Got == sizeof(big) && !memcmp(Read, big, sizeof(big)));
                CloseHandle(Handle);
            }
        }
        free(Read);
    }
    ExpectAdded("a package with deflated parts", NULL, &R);
    make_package(L"unlisted-txt.msix", "CN=Appx stage test signer", NULL, NULL, 4, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("an unlisted entry with a content type", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80080205);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("an unlisted entry with a content type (standard user)", &R, ERROR_INSTALL_INVALID_PACKAGE, HR_GENERIC);
    }

    /* what the worker refuses, with the codes measured on Windows 10 for an administrator and for a standard user */
    make_package(L"tampered.msix", "CN=Appx stage test signer", NULL, NULL, 1, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("a payload block the block map does not describe", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80080207);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("tampered block (standard user)", &R, ERROR_INSTALL_INVALID_PACKAGE, HR_GENERIC);
    }
    /* the service parses the signed manifest only after the signature has been verified on its own copy: a manifest changed after the package
     * was signed (one byte of its stored data) never reaches the parse, the worker or the journal */
    make_package(L"manifest-changed.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path);
    ok(ChangeStoredText(Path, "<Identity"), "manifest-changed: the manifest is not in the package as text\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("a manifest changed after signing", &R, ERROR_INSTALL_FAILED, MANIFEST_CHANGED_EXTENDED);
    make_package(L"arm64.msix", "CN=Appx stage test signer", "\"" PKG_ARCH "\"", "\"arm64\"", 0, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("arm64", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80073D10);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("arm64 (standard user)", &R, ERROR_INSTALL_INVALID_PACKAGE, HR_GENERIC);
    }
    make_package(L"minver.msix", "CN=Appx stage test signer", "MinVersion=\"10.0.17763.0\"", "MinVersion=\"10.0.99999.0\"", 0, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("MinVersion above this system", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80080204);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("MinVersion (standard user)", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80080204);
    }
    make_package(L"dependency.msix", "CN=Appx stage test signer", "</Dependencies>",
                 "<PackageDependency Name=\"Missing.Framework\" MinVersion=\"1.0.0.0\" Publisher=\"CN=Nobody\"/></Dependencies>", 0, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("a package dependency", &R, ERROR_INSTALL_INVALID_PACKAGE, 0x80073CF3);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("dependency (standard user)", &R, ERROR_INSTALL_INVALID_PACKAGE, HR_GENERIC);
    }

    /* the file: it is opened as the caller */
    Run(NULL, APPXSVC_OP_ADD, L"C:\\no-such-directory\\no-such.msix", &R);
    Expect("no such file", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
    Run(NULL, APPXSVC_OP_ADD, g_dir, &R);
    Expect("a directory", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, 0x80070005);
    Run(NULL, APPXSVC_OP_ADD, L"\\\\localhost\\c$\\x.msix", &R);
    Expect("a UNC path", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
    Run(NULL, APPXSVC_OP_ADD, L"relative.msix", &R);
    Expect("a relative path", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
    Run(NULL, APPXSVC_OP_ADD, L"C:\\CON", &R);
    Expect("a device", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
    if (StdToken)
    {
        /* a file that only administrators read: the standard user is refused as itself, whatever the service may read */
        WCHAR Secret[MAX_PATH];
        HANDLE File;

        _snwprintf(Secret, MAX_PATH, L"%ls\\secret.msix", g_dir);
        Sa.lpSecurityDescriptor = NULL;
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL);
        File = CreateFileW(Secret, GENERIC_WRITE, 0, &Sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        LocalFree(Sa.lpSecurityDescriptor);
        if (File != INVALID_HANDLE_VALUE)
        {
            DWORD Written;

            WriteFile(File, "secret", 6, &Written, NULL);
            CloseHandle(File);
            Run(StdToken, APPXSVC_OP_ADD, Secret, &R);
            Expect("a file the caller cannot read", &R, ERROR_INSTALL_OPEN_PACKAGE_FAILED, HR_ACCESS_DENIED);
        }
    }

    /* the policy: only Policies\Microsoft\Windows\Appx decides */
    SetPolicy(L"AllowAllTrustedApps", 0, FALSE);
    make_package(L"good3.msix", "CN=Appx stage test signer", NULL, NULL, 0, &Good, Path);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    Expect("sideloading off (administrator)", &R, ERROR_INSTALL_POLICY_FAILURE, 0x80073CFF);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("sideloading off (standard user)", &R, ERROR_INSTALL_POLICY_FAILURE, HR_GENERIC);
    }
    SetPolicy(L"AllowAllTrustedApps", 0, TRUE);
    SetPolicy(L"BlockNonAdminUserInstall", 1, FALSE);
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ExpectAdded("only administrators may install (administrator)", NULL, &R);
    if (StdToken)
    {
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        Expect("only administrators may install (standard user)", &R, ERROR_INSTALL_POLICY_FAILURE, HR_ACCESS_DENIED);
    }
    SetPolicy(L"BlockNonAdminUserInstall", 1, TRUE);

    /* the same operation with the stage kind runs the same way */
    /* a package of its own identity: nobody holds a key for it (the keys of the earlier rows stay in State 2 until a user side runs) */
    ok(make_package(L"keyless.msix", "CN=Appx stage test signer", "Test.App", "Test.Keyless", 0, &Good, Path), "package\n");
    Run(NULL, APPXSVC_OP_STAGE, Path, &R);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "stage: begin %lx state %lu error %lu extended %lx\n", R.begin, R.state, R.error, R.extended);
    ok(StagingCount() == 0, "stage: %lu items are left in the staging directory\n", StagingCount());
    ok(RootCount() == 1, "stage: %lu items are in the package root, expected the one package\n", RootCount());
    {
        /* a Stage gives nobody a key: a Remove by a caller without a key finds nothing and changes nothing (msix-7 review M1); an elevated
         * administrator's RemoveForAllUsers deletes the staged package's files and record */
        WCHAR Full[MAX_PATH];

        if (FirstRootEntry(Full, MAX_PATH))
        {
            Run(NULL, APPXSVC_OP_REMOVE, Full, &R);
            ok(R.state == APPXSVC_STATE_ERROR && R.extended == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "remove of a staged package without a key: state %lu error %lu extended %lx\n", R.state, R.error, R.extended);
            ok(RootCount() == 1, "the package must stay: %lu\n", RootCount());
            if (StdToken)
            {
                Run(StdToken, APPXSVC_OP_REMOVE_ALL_USERS, Full, &R);
                ok(R.begin == ERROR_ACCESS_DENIED, "a standard user's RemoveForAllUsers is refused at the door: begin %lu state %lu\n", R.begin, R.state);
                ok(RootCount() == 1, "the package must stay after a standard user's RemoveForAllUsers: %lu\n", RootCount());
            }
            Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &R);
            ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "remove for all users of the staged package: begin %lx state %lu error %lu extended %lx\n", R.begin, R.state, R.error, R.extended);
            ok(RootCount() == 0, "remove: %lu items are still in the package root\n", RootCount());
            Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &R);
            ok(R.state == APPXSVC_STATE_ERROR, "remove of a package that is not there: state %lu\n", R.state);
        }
        else skip("no package directory to remove\n");
    }

    /* the root and the staging directory have their protection, owned by SYSTEM */
    {
        WCHAR Root[MAX_PATH], ProgramFiles[MAX_PATH];
        PSECURITY_DESCRIPTOR Sd;
        PSID Owner;
        SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
        PSID System;

        if (!GetEnvironmentVariableW(L"ProgramFiles", ProgramFiles, MAX_PATH)) wcscpy(ProgramFiles, L"C:\\Program Files");
        _snwprintf(Root, MAX_PATH, L"%ls\\WindowsApps", ProgramFiles);
        AllocateAndInitializeSid(&Nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &System);
        ok(GetNamedSecurityInfoW(Root, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &Owner, NULL, NULL, NULL, &Sd) == ERROR_SUCCESS && EqualSid(Owner, System),
           "the package root is not owned by SYSTEM\n");
        LocalFree(Sd);
        FreeSid(System);
    }

    SweepRow(Service, &Good, Path);

    if (StdToken)
    {
        CloseHandle(StdToken);
        NetUserDel(NULL, Std);
    }
    ControlService(Service, SERVICE_CONTROL_STOP, &ServiceStatus);
    for (i = 0; i < 100; i++)
    {
        if (QueryServiceStatus(Service, &ServiceStatus) && ServiceStatus.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(100);
    }
    SelfHeal();
    free_signer(&Good);
    free_signer(&Eku);
    free_signer(&Untrusted);
    /* the test directory */
    {
        WCHAR Pattern[MAX_PATH], File[MAX_PATH];
        WIN32_FIND_DATAW Find;
        HANDLE Handle;

        _snwprintf(Pattern, MAX_PATH, L"%ls\\*", g_dir);
        Handle = FindFirstFileW(Pattern, &Find);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            do
            {
                _snwprintf(File, MAX_PATH, L"%ls\\%ls", g_dir, Find.cFileName);
                DeleteFileW(File);
            } while (FindNextFileW(Handle, &Find));
            FindClose(Handle);
        }
        RemoveDirectoryW(g_dir);
    }
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}

/* ---- AppxLyingWorker: a package worker that was taken over (B3) ----
 *
 * The product always runs %SystemRoot%\System32\appxwork.exe. This test, only when it is named on the command line and only for an elevated
 * administrator, moves that file aside, puts appxsvc_lyingworker.exe (the same worker, built to alter the manifest summary it sends: see
 * worker.c, APPXWORK_LIE; nothing of it is in the product) in its place, and installs a package that declares two services and a firewall rule.
 * Whatever the worker says, nothing the signed manifest does not say may be made. The original worker is put back in every way out of the test
 * (also by an atexit handler), and a left-over from an earlier run that was killed is put back first. Throwaway VMs only. */

#define WORKER_NAME     L"\\System32\\appxwork.exe"
#define WORKER_KEPT     L"\\System32\\appxwork.exe.k18orig"
#define LIE_SVC_A       L"Orm5LieSvcA"
#define LIE_SVC_B       L"Orm5LieSvcB"

static WCHAR g_worker[MAX_PATH], g_worker_kept[MAX_PATH];
static BOOL g_worker_swapped;

static void RestoreWorker(void)
{
    if (!g_worker[0] || GetFileAttributesW(g_worker_kept) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(g_worker);
    if (!MoveFileExW(g_worker_kept, g_worker, MOVEFILE_REPLACE_EXISTING)) trace("RESTORE OF %ls FAILED: %lu\n", g_worker, GetLastError());
    g_worker_swapped = FALSE;
}

static BOOL SwapWorker(void)
{
    WCHAR Lying[MAX_PATH], *Slash;

    GetModuleFileNameW(NULL, Lying, MAX_PATH);
    Slash = wcsrchr(Lying, L'\\');
    if (!Slash) return FALSE;
    wcscpy(Slash + 1, L"appxsvc_lyingworker.exe");
    if (GetFileAttributesW(Lying) == INVALID_FILE_ATTRIBUTES) return FALSE;
    if (!MoveFileExW(g_worker, g_worker_kept, MOVEFILE_REPLACE_EXISTING)) return FALSE;
    g_worker_swapped = TRUE;
    if (!CopyFileW(Lying, g_worker, FALSE)) { RestoreWorker(); return FALSE; }
    return TRUE;
}

static BOOL IsElevatedAdministrator(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID Admins = NULL;
    BOOL Member = FALSE;

    if (AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins))
    {
        CheckTokenMembership(NULL, Admins, &Member);
        FreeSid(Admins);
    }
    return Member;
}

static BOOL ServiceMissing(PCWSTR Name)
{
    SC_HANDLE Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), S;
    BOOL Missing = FALSE;

    if (!Scm) return FALSE;
    S = OpenServiceW(Scm, Name, SERVICE_QUERY_STATUS);
    if (S) CloseServiceHandle(S);
    else Missing = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
    CloseServiceHandle(Scm);
    return Missing;
}

/* the ports of the first rule of ours OurRules found */
static WCHAR g_rule_local[40], g_rule_remote[40];
static const WCHAR *g_set_remote;        /* when set, OurRules gives the first rule of ours these remote ports */
static BOOL g_no_remote;                 /* make_lie_package: the rule declares no remote ports */

/* how many firewall rules of ours (NitroAppx ...) exist; -1: the firewall could not be read */
static LONG OurRules(void)
{
    static const GUID ClsidPolicy = { 0xE2B3C97F, 0x6AE1, 0x41AC, { 0x81, 0x7A, 0xF6, 0xF9, 0x21, 0x66, 0xD7, 0xDD } };
    static const GUID IidPolicy = { 0x98325047, 0xC671, 0x4174, { 0x8D, 0x81, 0xDE, 0xFC, 0xD3, 0xF0, 0x31, 0x86 } };
    static const GUID IidRule = { 0xAF230D27, 0xBABA, 0x4E42, { 0xAC, 0xED, 0xF5, 0x24, 0xF2, 0x2C, 0xFC, 0xE2 } };
    INetFwPolicy2 *Policy = NULL;
    INetFwRules *Rules = NULL;
    IUnknown *Unknown = NULL;
    IEnumVARIANT *Enum = NULL;
    LONG Count = -1;
    VARIANT V;
    ULONG Got;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    g_rule_local[0] = g_rule_remote[0] = 0;
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return -1;
    if (SUCCEEDED(CoCreateInstance(&ClsidPolicy, NULL, CLSCTX_INPROC_SERVER, &IidPolicy, (void **)&Policy)) &&
        SUCCEEDED(INetFwPolicy2_get_Rules(Policy, &Rules)) && SUCCEEDED(INetFwRules_get__NewEnum(Rules, &Unknown)) && Unknown &&
        SUCCEEDED(IUnknown_QueryInterface(Unknown, &IID_IEnumVARIANT, (void **)&Enum)))
    {
        Count = 0;
        VariantInit(&V);
        while (IEnumVARIANT_Next(Enum, 1, &V, &Got) == S_OK && Got == 1)
        {
            INetFwRule *Rule = NULL;

            if (V_VT(&V) == VT_DISPATCH && V_DISPATCH(&V) &&
                SUCCEEDED(IDispatch_QueryInterface(V_DISPATCH(&V), &IidRule, (void **)&Rule)) && Rule)
            {
                BSTR Name = NULL;

                if (SUCCEEDED(INetFwRule_get_Name(Rule, &Name)) && Name && !wcsncmp(Name, L"NitroAppx ", 10))
                {
                    BSTR Local = NULL, Remote = NULL;

                    if (++Count == 1)
                    {
                        if (g_set_remote)
                        {
                            BSTR Put = SysAllocString(g_set_remote);

                            INetFwRule_put_RemotePorts(Rule, Put);
                            SysFreeString(Put);
                        }
                        if (SUCCEEDED(INetFwRule_get_LocalPorts(Rule, &Local)) && Local) { wcsncpy(g_rule_local, Local, 39); g_rule_local[39] = 0; }
                        if (SUCCEEDED(INetFwRule_get_RemotePorts(Rule, &Remote)) && Remote) { wcsncpy(g_rule_remote, Remote, 39); g_rule_remote[39] = 0; }
                    }
                    SysFreeString(Local);
                    SysFreeString(Remote);
                }
                SysFreeString(Name);
                INetFwRule_Release(Rule);
            }
            VariantClear(&V);
        }
    }
    if (Enum) IEnumVARIANT_Release(Enum);
    if (Unknown) IUnknown_Release(Unknown);
    if (Rules) INetFwRules_Release(Rules);
    if (Policy) INetFwPolicy2_Release(Policy);
    if (SUCCEEDED(hr)) CoUninitialize();
    return Count;
}

/* the package records of the store that belong to this test's own families: how many */
static DWORD StoredPackages(void)
{
    HKEY Key;
    DWORD Count = 0, i, Length;
    WCHAR Name[300];

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages", 0, KEY_ENUMERATE_SUB_KEYS, &Key) == ERROR_SUCCESS)
    {
        for (i = 0; ; i++)
        {
            Length = ARRAYSIZE(Name);
            if (RegEnumKeyExW(Key, i, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            if (IsOwnName(Name)) Count++;
        }
        RegCloseKey(Key);
    }
    return Count;
}

static void CleanLie(void)
{
    WCHAR Left[MAX_PATH];
    struct result Gone;
    DWORD Tries;

    for (Tries = 0; Tries < 4 && FirstRootEntry(Left, MAX_PATH); Tries++) Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Left, &Gone);
    DropService(LIE_SVC_A);
    DropService(LIE_SVC_B);
}

/* the package of the rows: service A (LocalService), service B (LocalSystem, with localSystemServices), one rule (TCP in 5000-5001, private) */
static BOOL make_lie_package(const char *Mode, const struct signer *Signer, WCHAR *Path)
{
    static char Manifest[4096];
    char Ext[2048];
    BOOL Ok;

    strcpy(Manifest, pk_default_manifest);
    ReplaceOnce(Manifest, "IgnorableNamespaces=\"uap rescap\"", NS_DESKTOP6 NS_DESKTOP2 "IgnorableNamespaces=\"uap rescap desktop6 desktop2\"");
    ReplaceOnce(Manifest, "<rescap:Capability Name=\"runFullTrust\"/>",
                "<rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"packagedServices\"/><rescap:Capability Name=\"localSystemServices\"/>");
    strcpy(Ext, "<Extensions>"
           "<desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
           "<desktop6:Service Name=\"" "Orm5LieSvcA" "\" StartupType=\"manual\" StartAccount=\"localService\"/></desktop6:Extension>"
           "<desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
           "<desktop6:Service Name=\"" "Orm5LieSvcB" "\" StartupType=\"manual\" StartAccount=\"localSystem\"/></desktop6:Extension>"
           "</Extensions></Application></Applications>"
           "<Extensions><desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app\\Tool.exe\">"
           "<desktop2:Rule Direction=\"in\" IPProtocol=\"TCP\" Profile=\"private\" LocalPortMin=\"5000\" LocalPortMax=\"5001\" RemotePortMin=\"6000\" RemotePortMax=\"6001\"/>"
           "</desktop2:FirewallRules></desktop2:Extension></Extensions>");
    ReplaceOnce(Manifest, "</Application></Applications>", Ext);
    if (g_no_remote) ReplaceOnce(Manifest, " RemotePortMin=\"6000\" RemotePortMax=\"6001\"", "");
    g_base_manifest = Manifest;
    g_lie_mode = Mode;
    Ok = make_package(L"lie.msix", "CN=Appx stage test signer", NULL, NULL, 0, Signer, Path);
    g_lie_mode = NULL;
    g_base_manifest = NULL;
    return Ok;
}

START_TEST(AppxLyingWorker)
{
    static const char *const Names[] =
    {
        "none (control)", "a service account LocalService to LocalSystem", "the names of the two services swapped", "the rule's ports 5000-5001 to 1-65535",
        "the rule's direction and profile", "an extra rule", "a capability the manifest does not have", "the services and the rule dropped", "the identity's name",
    };
    HMODULE Mssign = LoadLibraryW(L"mssign32.dll");
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service = NULL;
    struct signer Good;
    WCHAR Path[MAX_PATH], Windows[MAX_PATH];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    struct result R;
    DWORD i, Packages;
    char Mode[4];

    if (argc < 2 || _stricmp(argv[1], "AppxLyingWorker"))
    {
        skip("AppxLyingWorker replaces the system's package worker: it runs only when it is named on the command line\n");
        return;
    }
    pSignerSign = Mssign ? (PFN_SignerSign)GetProcAddress(Mssign, "SignerSign") : NULL;
    if (!pSignerSign || !Manager) { skip("no mssign32 or no service manager\n"); return; }
    if (!IsElevatedAdministrator()) { skip("an elevated administrator is needed\n"); return; }
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP);
    ok(Service != NULL, "OpenService: %lu\n", GetLastError());
    if (!Service) return;
    GetSystemWindowsDirectoryW(Windows, MAX_PATH);
    _snwprintf(g_worker, MAX_PATH, L"%ls%ls", Windows, WORKER_NAME);
    _snwprintf(g_worker_kept, MAX_PATH, L"%ls%ls", Windows, WORKER_KEPT);
    RestoreWorker();                    /* a left-over of a run that was killed */
    atexit(RestoreWorker);
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));

    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 64, L"appxlie-%lx", GetTickCount());
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;WD)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL);
    ok(CreateDirectoryW(g_dir, &Sa), "CreateDirectory(%ls): %lu\n", g_dir, GetLastError());
    LocalFree(Sa.lpSecurityDescriptor);
    if (!make_signer(&Good, L"CN=Appx stage test signer", FALSE, TRUE)) { ok(0, "no certificate: %lu\n", GetLastError()); return; }
    ok(StartIt(Service), "the service did not start: %lu\n", GetLastError());
    CleanLie();
    ok(RootCount() == 0 && StagingCount() == 0, "the root or the staging directory is not empty before the rows\n");
    Packages = StoredPackages();
    ok(Packages == 0, "%lu package records before the rows\n", Packages);

    if (!SwapWorker()) { skip("appxsvc_lyingworker.exe is not next to the test, or the worker cannot be replaced: %lu\n", GetLastError()); free_signer(&Good); return; }
    for (i = 0; i <= 8; i++)
    {
        sprintf(Mode, "%lu", i);
        DropService(LIE_SVC_A);
        DropService(LIE_SVC_B);
        ok(make_lie_package(Mode, &Good, Path), "package\n");
        Run(NULL, APPXSVC_OP_ADD, Path, &R);
        if (i == 0)
        {
            WCHAR Image[MAX_PATH * 2], Account[100];
            DWORD Start;

            ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "mode 0: begin %lx state %lu error %lu extended %lx\n", R.begin, R.state, R.error, R.extended);
            ok(ServiceConfig(LIE_SVC_A, Image, _countof(Image), &Start, Account, _countof(Account)) && !_wcsicmp(Account, L"NT AUTHORITY\\LocalService"), "mode 0: service A\n");
            ok(ServiceConfig(LIE_SVC_B, Image, _countof(Image), &Start, Account, _countof(Account)) && !_wcsicmp(Account, L"LocalSystem"), "mode 0: service B\n");
            ok(OurRules() == 1, "mode 0: %ld rules\n", OurRules());
            ok(!wcscmp(g_rule_local, L"5000-5001") && !wcscmp(g_rule_remote, L"6000-6001"),
               "mode 0: the rule has local ports '%ls' and remote ports '%ls', declared 5000-5001 and 6000-6001\n", g_rule_local, g_rule_remote);
            ok(StoredPackages() == 1, "mode 0: %lu package records\n", StoredPackages());
            CleanLie();
        }
        else
        {
            char What[120];

            /* refused as an invalid package, and nothing of it is made: no staging directory, no package, no record, no service, no rule */
            sprintf(What, "a worker that lies (%s)", Names[i]);
            Expect(What, &R, ERROR_INSTALL_INVALID_PACKAGE, HRESULT_FROM_WIN32(ERROR_INSTALL_INVALID_PACKAGE));
            ok(ServiceMissing(LIE_SVC_A) && ServiceMissing(LIE_SVC_B), "%s: a service was made\n", What);
            ok(OurRules() == 0, "%s: %ld firewall rules were made\n", What, OurRules());
            ok(StoredPackages() == 0, "%s: %lu package records\n", What, StoredPackages());
            CleanLie();
        }
    }
    RestoreWorker();
    ok(GetFileAttributesW(g_worker_kept) == INVALID_FILE_ATTRIBUTES, "the original worker was not put back\n");
    free_signer(&Good);
}

/* ---- AppxUpgrade: a package staged by an earlier build (a record in the older format) is added again by the present service ----
 *
 * Named only, elevated administrator, throwaway VMs. The record of a package that was staged by an earlier service has no remote ports on the
 * line of its firewall rule, and its rule has none either. This test stages the package with the present service, then makes the record and
 * the rule look like that (the record's line is cut back to the older format by hand; the rule's remote ports are put back to "*"), and adds
 * the package again: for a standard user and for an administrator. */

static BOOL PlantOldRecord(PCWSTR Full)
{
    WCHAR Path[700], Buf[1400], *Bar = NULL, *R;
    DWORD Type, Size = sizeof(Buf) - 4, i;
    HKEY Key;
    BOOL Done = FALSE;

    _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Full);
    Path[_countof(Path) - 1] = 0;
    DWORD Err = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);

    if (Err) return FALSE;
    memset(Buf, 0, sizeof(Buf));
    Err = RegQueryValueExW(Key, L"FirewallRules", NULL, &Type, (BYTE *)Buf, &Size);
    if (!Err && Type == REG_MULTI_SZ)
    {
        R = Buf;
        for (i = 0; i < 4 && R; i++) { Bar = wcschr(R, L'|'); R = Bar ? Bar + 1 : NULL; }
        if (R)
        {
            WCHAR *B1 = wcschr(R, L'|'), *B2 = B1 ? wcschr(B1 + 1, L'|') : NULL;

            if (B2)
            {
                memmove(R, B2 + 1, (wcslen(B2 + 1) + 1) * sizeof(WCHAR));
                Size = (DWORD)((wcslen(Buf) + 2) * sizeof(WCHAR));
                Buf[wcslen(Buf) + 1] = 0;
                Done = !RegSetValueExW(Key, L"FirewallRules", 0, REG_MULTI_SZ, (const BYTE *)Buf, Size);
            }
        }
    }
    RegCloseKey(Key);
    return Done;
}

/* the package's record is written by the service alone (an administrator cannot open it for writing): the older format is planted by a SYSTEM
 * task that runs this program with "plant" */
static BOOL PlantAsSystem(PCWSTR Full)
{
    WCHAR Exe[MAX_PATH], Result[MAX_PATH], Command[MAX_PATH * 3];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    HANDLE File;
    DWORD Tries, Read = 0;
    char Text[8] = "";
    BOOL Done = FALSE;

    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    _snwprintf(Result, _countof(Result), L"%ls\\plant.txt", g_dir);
    DeleteFileW(Result);
    if (wcschr(Exe, L' ') || wcschr(Result, L' ')) return FALSE;
    wcscpy(Command, L"schtasks.exe /delete /tn NitroUpgrade /f");
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        WaitForSingleObject(Info.hProcess, 30000);
        CloseHandle(Info.hThread); CloseHandle(Info.hProcess);
    }
    if (!ArmResult(Result)) return FALSE;
    _snwprintf(Command, _countof(Command), L"schtasks.exe /create /tn NitroUpgrade /tr \"%ls AppxUpgrade plant %ls %ls\" /sc once /sd 01/01/2020 /st 00:00 /ru SYSTEM /f", Exe, Full, Result);
    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_HIDE;
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        WaitForSingleObject(Info.hProcess, 30000);
        CloseHandle(Info.hThread); CloseHandle(Info.hProcess);
    }
    wcscpy(Command, L"schtasks.exe /run /tn NitroUpgrade");
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        WaitForSingleObject(Info.hProcess, 30000);
        CloseHandle(Info.hThread); CloseHandle(Info.hProcess);
    }
    for (Tries = 0; Tries < 120 && !Done; Tries++)
    {
        File = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Done = ReadFile(File, Text, sizeof(Text) - 1, &Read, NULL) && Read;
            CloseHandle(File);
        }
        if (!Done) Sleep(500);
    }
    ok(TaskGone(L"NitroUpgrade"), "the task NitroUpgrade is still there\n");
    DisarmResult(Result);
    return Done && Text[0] == '1';
}

/* the id of the firewall rule of ours (the name of its value in the rule store); empty when there is none */
static void OurRuleId(WCHAR *Id, DWORD Units)
{
    HKEY Key;
    DWORD Index, NameLen, DataLen, Type;
    WCHAR Name[200], Data[2048];

    Id[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules", 0, KEY_QUERY_VALUE, &Key)) return;
    for (Index = 0; ; Index++)
    {
        NameLen = _countof(Name);
        DataLen = sizeof(Data) - sizeof(WCHAR);
        if (RegEnumValueW(Key, Index, Name, &NameLen, NULL, &Type, (BYTE *)Data, &DataLen)) break;
        Data[DataLen / sizeof(WCHAR)] = 0;
        if ((Type == REG_SZ || Type == REG_MULTI_SZ) && wcsstr(Data, L"Name=NitroAppx ")) { wcsncpy(Id, Name, Units - 1); Id[Units - 1] = 0; break; }
    }
    RegCloseKey(Key);
}

static void UpgradeCase(const char *What, BOOL Declared, const struct signer *Good, HANDLE StdToken, PWSTR Path)
{
    struct result R, Gone;
    WCHAR Full[MAX_PATH], Id1[200], Id2[200], Id3[200], Id5[200];

    CleanLie();
    g_no_remote = !Declared;
    ok(make_lie_package(NULL, Good, Path), "%s: package\n", What);
    g_no_remote = FALSE;
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "%s: first add: begin %lx state %lu error %lu extended %lx\n", What, R.begin, R.state, R.error, R.extended);
    if (!FirstRootEntry(Full, MAX_PATH)) { ok(0, "%s: no package\n", What); return; }
    ok(OurRules() == 1, "%s: %ld rules\n", What, OurRules());
    ok(!Declared || !wcscmp(g_rule_remote, L"6000-6001"), "%s: the rule's remote ports '%ls'\n", What, g_rule_remote);
    /* the package added again, nothing changed: the rule is the same rule (the same id in the rule store) */
    OurRuleId(Id1, _countof(Id1));
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "%s: second add: begin %lx state %lu error %lu extended %lx\n", What, R.begin, R.state, R.error, R.extended);
    OurRuleId(Id2, _countof(Id2));
    trace("%s: rule id %ls, after the second add %ls\n", What, Id1, Id2);
    ok(Id1[0] && !wcscmp(Id1, Id2), "%s: the rule id changed on an add of an unchanged package: %ls to %ls\n", What, Id1, Id2);
    /* an earlier service made the rule without remote ports and the record without them on the line */
    ok(PlantAsSystem(Full), "%s: the old-format record was not planted\n", What);
    g_set_remote = L"*";
    OurRules();
    g_set_remote = NULL;
    OurRules();
    ok(!wcscmp(g_rule_remote, L"*"), "%s: the rule's remote ports '%ls' after planting\n", What, g_rule_remote);
    OurRuleId(Id3, _countof(Id3));
    ok(ServiceMissing(LIE_SVC_A) == FALSE, "%s: the service is gone\n", What);

    if (StdToken)
    {
        /* a package that has a service or a rule is added by an administrator only, staged before or not (the record is never changed by a
         * standard user): refused with the measured code, and the machine and the record are as they were */
        Run(StdToken, APPXSVC_OP_ADD, Path, &R);
        ok(R.begin == 0 && R.state == APPXSVC_STATE_ERROR && R.extended == HR_GENERIC, "%s: standard user re-add: begin %lx state %lu error %lu extended %lx (expected refused 0x80073D19)\n", What, R.begin, R.state, R.error, R.extended);
        ok(OurRules() == 1 && !wcscmp(g_rule_remote, L"*") && !ServiceMissing(LIE_SVC_A), "%s: the refused re-add changed the machine: %ld rules, remote '%ls'\n", What, OurRules(), g_rule_remote);
    }
    else skip("no standard user\n");
    Run(NULL, APPXSVC_OP_ADD, Path, &R);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "%s: administrator re-add: begin %lx state %lu error %lu extended %lx\n", What, R.begin, R.state, R.error, R.extended);
    ok(OurRules() == 1 && !ServiceMissing(LIE_SVC_A), "%s: after the administrator's re-add: %ld rules\n", What, OurRules());
    OurRuleId(Id5, _countof(Id5));
    trace("%s: rule id after planting %ls, after the administrator's re-add %ls\n", What, Id3, Id5);
    /* nothing differs but the format of the record (no remote ports declared, and the rule has all of them): the rule is not made again */
    if (!Declared) ok(Id3[0] && !wcscmp(Id3, Id5), "%s: the rule was made again: id %ls to %ls\n", What, Id3, Id5);
    if (Declared) ok(!wcscmp(g_rule_remote, L"6000-6001"), "%s: the rule's remote ports '%ls', declared 6000-6001\n", What, g_rule_remote);
    Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
    ok(Gone.begin == 0 && Gone.state == APPXSVC_STATE_COMPLETED, "%s: remove: %lx %lu\n", What, Gone.begin, Gone.state);
    ok(OurRules() == 0 && StoredPackages() == 0 && ServiceMissing(LIE_SVC_A), "%s: something stayed after the removal\n", What);
    CleanLie();
}

START_TEST(AppxUpgrade)
{
    HMODULE Mssign = LoadLibraryW(L"mssign32.dll");
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service = NULL;
    struct signer Good;
    WCHAR Path[MAX_PATH], Std[32] = L"";
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE StdToken;
    DWORD i;

    if (argc >= 5 && !_stricmp(argv[1], "AppxUpgrade") && !strcmp(argv[2], "plant"))
    {
        WCHAR Full[MAX_PATH], Result[MAX_PATH];
        HANDLE File;
        DWORD Written;
        BOOL Done;

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Full, MAX_PATH);
        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Result, MAX_PATH);
        if (!ResultArmed(Result)) return;
        Done = PlantOldRecord(Full);
        File = CreateFileW(Result, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (File != INVALID_HANDLE_VALUE) { WriteFile(File, Done ? "1" : "0", 1, &Written, NULL); CloseHandle(File); }
        return;
    }
    if (argc < 2 || _stricmp(argv[1], "AppxUpgrade"))
    {
        skip("AppxUpgrade changes the machine's records: it runs only when it is named on the command line\n");
        return;
    }
    pSignerSign = Mssign ? (PFN_SignerSign)GetProcAddress(Mssign, "SignerSign") : NULL;
    if (!pSignerSign || !Manager) { skip("no mssign32 or no service manager\n"); return; }
    if (!IsElevatedAdministrator()) { skip("an elevated administrator is needed\n"); return; }
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP);
    ok(Service != NULL, "OpenService: %lu\n", GetLastError());
    if (!Service) return;
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));
    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 64, L"appxup-%lx", GetTickCount());
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;WD)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL);
    ok(CreateDirectoryW(g_dir, &Sa), "CreateDirectory(%ls): %lu\n", g_dir, GetLastError());
    LocalFree(Sa.lpSecurityDescriptor);
    if (!make_signer(&Good, L"CN=Appx stage test signer", FALSE, TRUE)) { ok(0, "no certificate: %lu\n", GetLastError()); return; }
    ok(StartIt(Service), "the service did not start: %lu\n", GetLastError());
    CleanLie();
    /* a task of a run that was killed */
    ok(TaskGone(L"NitroUpgrade"), "self-heal: the task NitroUpgrade is still there\n");
    ok(RootCount() == 0 && StoredPackages() == 0, "the root or the store is not empty before the rows\n");
    StdToken = LogonStandardUser(Std, _countof(Std));
    UpgradeCase("rule with declared remote ports", TRUE, &Good, StdToken, Path);
    UpgradeCase("rule without remote ports", FALSE, &Good, StdToken, Path);
    ok(TaskGone(L"NitroUpgrade"), "the task NitroUpgrade is still there at the end\n");
    free_signer(&Good);
}

/* ---- AppxQuotaPost: the post-land rows of the review of the quota and the sweep (REVIEW-O4.md, "Post-land rows") ----
 * Named only, elevated administrator, throwaway VMs. The record of a package is written by the service alone: the records are changed by a
 * SYSTEM task that runs this program with "plant" (as AppxUpgrade does). */

/* the measurements go to a file (the harness prints it after the run): the test output of a passing run is only the count */
static void Note(const char *Format, ...)
{
    char Text[512];
    va_list Args;
    HANDLE File;
    DWORD Written;

    va_start(Args, Format);
    vsnprintf(Text, sizeof(Text), Format, Args);
    va_end(Args);
    File = CreateFileW(L"C:\\chk\\q\\info.txt", FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Text, (DWORD)strlen(Text), &Written, NULL);
        CloseHandle(File);
    }
}

static BOOL PlantMode(PCWSTR Mode, PCWSTR Full)
{
    WCHAR Path[700], Family[260], Prov[300];
    DWORD Type, Size, Index, Len;
    HKEY Key, Packages;
    BOOL Done = FALSE;
    WCHAR Name[300];

    if (!wcscmp(Mode, L"oldall"))
    {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages", 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &Packages)) return FALSE;
        Done = TRUE;
        for (Index = 0; ; Index++)
        {
            Len = _countof(Name);
            if (RegEnumKeyExW(Packages, Index, Name, &Len, NULL, NULL, NULL, NULL)) break;
            if (!RegOpenKeyExW(Packages, Name, 0, KEY_SET_VALUE, &Key))
            {
                RegDeleteValueW(Key, L"StagedBy");
                RegDeleteValueW(Key, L"StagedBytes");
                RegDeleteValueW(Key, L"StagedTime");
                RegCloseKey(Key);
            }
            else Done = FALSE;
        }
        RegCloseKey(Packages);
        return Done;
    }
    _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Full);
    Path[_countof(Path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key)) return FALSE;
    if (!wcscmp(Mode, L"old"))
    {
        RegDeleteValueW(Key, L"StagedBy");
        RegDeleteValueW(Key, L"StagedBytes");
        RegDeleteValueW(Key, L"StagedTime");
        Done = TRUE;
    }
    else if (!wcscmp(Mode, L"prov") || !wcscmp(Mode, L"unprov"))
    {
        HKEY ProvKey;

        Size = sizeof(Family) - sizeof(WCHAR);
        memset(Family, 0, sizeof(Family));
        if (!RegQueryValueExW(Key, L"Family", NULL, &Type, (BYTE *)Family, &Size) && Type == REG_SZ)
        {
            _snwprintf(Prov, _countof(Prov), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Provisioned");
            if (!wcscmp(Mode, L"prov"))
                Done = !RegCreateKeyExW(HKEY_LOCAL_MACHINE, Prov, 0, NULL, 0, KEY_SET_VALUE, NULL, &ProvKey, NULL) &&
                       !RegSetValueExW(ProvKey, Family, 0, REG_SZ, (const BYTE *)Full, (DWORD)(wcslen(Full) + 1) * sizeof(WCHAR));
            else
                Done = !RegOpenKeyExW(HKEY_LOCAL_MACHINE, Prov, 0, KEY_SET_VALUE, &ProvKey) && !RegDeleteValueW(ProvKey, Family);
            if (Done) RegCloseKey(ProvKey);
        }
    }
    RegCloseKey(Key);
    return Done;
}

static BOOL PlantAsSystemMode(PCWSTR Mode, PCWSTR Full)
{
    WCHAR Exe[MAX_PATH], Result[MAX_PATH], Command[MAX_PATH * 3];
    HANDLE File;
    DWORD Tries, Read = 0;
    char Text[8] = "";
    BOOL Done = FALSE;

    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    _snwprintf(Result, _countof(Result), L"%ls\\plantq.txt", g_dir);
    DeleteFileW(Result);
    if (wcschr(Exe, L' ') || wcschr(Result, L' ')) return FALSE;
    /* start date long past (the task does not fire by itself), and the program acts only when <result>.armed exists: "oldall" changes every record */
    ok(TaskGone(L"NitroQuotaPost"), "plant: an earlier task NitroQuotaPost is still there\n");
    if (!ArmResult(Result)) return FALSE;
    _snwprintf(Command, _countof(Command), L"schtasks.exe /create /tn NitroQuotaPost /tr \"%ls AppxQuotaPost plant %ls %ls %ls\" /sc once /sd 01/01/2020 /st 00:00 /ru SYSTEM /f", Exe, Mode, Full ? Full : L"-", Result);
    RunWait(Command, 30000);
    wcscpy(Command, L"schtasks.exe /run /tn NitroQuotaPost");
    RunWait(Command, 30000);
    for (Tries = 0; Tries < 120 && !Done; Tries++)
    {
        File = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Done = ReadFile(File, Text, sizeof(Text) - 1, &Read, NULL) && Read;
            CloseHandle(File);
        }
        if (!Done) Sleep(500);
    }
    ok(TaskGone(L"NitroQuotaPost"), "plant: the task NitroQuotaPost is still there\n");
    DisarmResult(Result);
    return Done && Text[0] == '1';
}

static void StopIt(SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    DWORD i;

    ControlService(Service, SERVICE_CONTROL_STOP, &Status);
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED; i++) Sleep(100);
}

/* waits up to Seconds for the root to hold Count entries */
static BOOL WaitRoot(DWORD Count, DWORD Seconds)
{
    DWORD i;

    for (i = 0; i < Seconds * 2 && RootCount() != Count; i++) Sleep(500);
    return RootCount() == Count;
}

static void EmptyRoot(void)
{
    WCHAR Left[MAX_PATH];
    struct result Gone;
    DWORD Tries;

    for (Tries = 0; Tries < 200 && FirstRootEntry(Left, MAX_PATH); Tries++) Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Left, &Gone);
}

static DWORD RecordState(PCWSTR Full)
{
    WCHAR Path[700];
    HKEY Key;
    DWORD State = 0, Size = sizeof(State), Type;

    _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Full);
    Path[_countof(Path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key)) return 0;
    if (RegQueryValueExW(Key, L"State", NULL, &Type, (BYTE *)&State, &Size) || Type != REG_DWORD) State = 0;
    RegCloseKey(Key);
    return State;
}

static BOOL RecordHas(PCWSTR Full, PCWSTR Value)
{
    WCHAR Path[700];
    HKEY Key;
    BOOL Has;

    _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Full);
    Path[_countof(Path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key)) return FALSE;
    Has = !RegQueryValueExW(Key, Value, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);
    return Has;
}

static BOOL StageNamed(PCWSTR File, PCSTR Name, const struct signer *Good, struct result *R)
{
    WCHAR Path[MAX_PATH];
    char Id[64];

    sprintf(Id, "Test.%s", Name);
    if (!make_package(File, "CN=Appx stage test signer", "Test.App", Id, 0, Good, Path)) return FALSE;
    Run(NULL, APPXSVC_OP_STAGE, Path, R);
    return TRUE;
}

/* row 2: the record of an earlier service (no StagedBy) that is older than the limit: swept at the first start; a provisioned one stays */
static void UpgradeRows(SC_HANDLE Service, const struct signer *Good)
{
    struct result R;
    WCHAR Full[MAX_PATH];

    EmptyRoot();
    ok(StageNamed(L"up1.msix", "Up1", Good, &R) && R.state == APPXSVC_STATE_COMPLETED, "U1: stage: %lx %lu %lu\n", R.begin, R.state, R.error);
    ok(FirstRootEntry(Full, MAX_PATH) && RecordHas(Full, L"StagedBy"), "U1: the record has no StagedBy to begin with\n");
    ok(PlantAsSystemMode(L"old", Full), "U1: the record was not changed to the older format\n");
    ok(!RecordHas(Full, L"StagedBy") && !RecordHas(Full, L"StagedTime"), "U1: the record still has StagedBy or StagedTime\n");
    StopIt(Service);
    ok(StartIt(Service), "U1: the service does not start\n");
    ok(WaitRoot(0, 30), "U1: the record without StagedBy and without a time is still in the root (%lu)\n", RootCount());
    ok(StagingCount() == 0, "U1: the staging directory is not empty\n");
    ok(RecordState(Full) == 0, "U1: the record is still there (state %lu)\n", RecordState(Full));

    /* provisioned: stays; no longer provisioned: goes at the next start */
    ok(StageNamed(L"up2.msix", "Up2", Good, &R) && R.state == APPXSVC_STATE_COMPLETED, "U2: stage: %lx %lu %lu\n", R.begin, R.state, R.error);
    ok(FirstRootEntry(Full, MAX_PATH), "U2: no package\n");
    ok(PlantAsSystemMode(L"old", Full), "U2: old\n");
    ok(PlantAsSystemMode(L"prov", Full), "U2: provisioning was not planted\n");
    StopIt(Service);
    ok(StartIt(Service), "U2: the service does not start\n");
    Sleep(8000);
    ok(RootCount() == 1 && RecordState(Full) == 1, "U2: the provisioned package was swept (root %lu, state %lu)\n", RootCount(), RecordState(Full));
    ok(PlantAsSystemMode(L"unprov", Full), "U2: provisioning was not removed\n");
    StopIt(Service);
    ok(StartIt(Service), "U2: the service does not start\n");
    ok(WaitRoot(0, 30), "U2: the package that is no longer provisioned is still in the root (%lu)\n", RootCount());
    StopIt(Service);
    EmptyRoot();
}

/* row 3: a filtered administrator is a limited caller: the 17th Stage is refused */
static void FilteredRow(const struct signer *Good)
{
    HANDLE Token = ImpersonationAt(0, TRUE);
    struct result R;
    WCHAR Path[MAX_PATH];
    char Id[32];
    DWORD i, Refused = 0;

    EmptyRoot();
    if (!Token) { skip("no filtered token: %lu\n", GetLastError()); return; }
    for (i = 0; i < 16; i++)
    {
        sprintf(Id, "Test.Fa%02lu", i);
        if (!make_package(L"fa.msix", "CN=Appx stage test signer", "Test.App", Id, 0, Good, Path)) { ok(0, "F: package %lu\n", i); break; }
        Run(Token, APPXSVC_OP_STAGE, Path, &R);
        ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "F: stage %lu by the filtered administrator: begin %lx state %lu error %lu extended %lx\n", i, R.begin, R.state, R.error, R.extended);
    }
    ok(RootCount() == 16, "F: %lu packages after 16 stages\n", RootCount());
    make_package(L"fa17.msix", "CN=Appx stage test signer", "Test.App", "Test.Fa17", 0, Good, Path);
    Run(Token, APPXSVC_OP_STAGE, Path, &R);
    Refused = (R.state == APPXSVC_STATE_ERROR) && (R.error == 0x80073CF4 || R.extended == 0x80073CF4 || R.error == ERROR_INSTALL_OUT_OF_DISK_SPACE);
    ok(Refused, "F: the 17th stage of the filtered administrator: begin %lx state %lu error %lx extended %lx (expected refused 0x80073CF4)\n", R.begin, R.state, R.error, R.extended);
    ok(RootCount() == 16, "F: %lu packages after the refusal\n", RootCount());
    /* the elevated administrator is not limited */
    Run(NULL, APPXSVC_OP_STAGE, Path, &R);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "F: the elevated administrator's 17th: begin %lx state %lu error %lx extended %lx\n", R.begin, R.state, R.error, R.extended);
    CloseHandle(Token);
    EmptyRoot();
}

/* row 4: the program of a staged package runs when the sweep comes */
static void RunningRow(SC_HANDLE Service, const struct signer *Good)
{
    struct result R;
    WCHAR Full[MAX_PATH], Exe[MAX_PATH], Self[MAX_PATH], Root[MAX_PATH], Command[MAX_PATH * 2];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    HANDLE File;
    DWORD Size, Read, i;
    BYTE *Data;

    EmptyRoot();
    GetModuleFileNameW(NULL, Self, MAX_PATH);
    File = CreateFileW(Self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) { skip("cannot read this program\n"); return; }
    Size = GetFileSize(File, NULL);
    Data = malloc(Size);
    ok(ReadFile(File, Data, Size, &Read, NULL) && Read == Size, "W: read of this program\n");
    CloseHandle(File);
    g_tool_data = Data;
    g_tool_len = Size;
    {
        /* what the file system says to a delete of a program that runs (Windows refuses it with a sharing or access error: VERIFY ON ORACLE) */
        WCHAR Probe[MAX_PATH], Cmd[MAX_PATH * 2];
        STARTUPINFOW Su = { sizeof(Su) };
        PROCESS_INFORMATION Pi;
        DWORD Err;

        _snwprintf(Probe, _countof(Probe), L"%ls\\probe.exe", g_dir);
        if (CopyFileW(Self, Probe, FALSE))
        {
            _snwprintf(Cmd, _countof(Cmd), L"\"%ls\" AppxQuotaPost hold", Probe);
            Su.dwFlags = STARTF_USESHOWWINDOW;
            Su.wShowWindow = SW_HIDE;
            if (CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Su, &Pi))
            {
                Sleep(1500);
                SetLastError(0);
                Err = DeleteFileW(Probe) ? 0 : GetLastError();
                Note("W: DeleteFile of a running program: %s, error %lu\n", Err ? "failed" : "succeeded", Err);
                if (Err)
                {
                    Err = MoveFileExW(Probe, L"C:\\chk\\q\\moved.exe", 0) ? 0 : GetLastError();
                    Note("W: MoveFile of the running program: error %lu\n", Err);
                }
                TerminateProcess(Pi.hProcess, 0);
                WaitForSingleObject(Pi.hProcess, 10000);
                CloseHandle(Pi.hThread);
                CloseHandle(Pi.hProcess);
            }
            DeleteFileW(Probe);
            DeleteFileW(L"C:\\chk\\q\\moved.exe");
        }
    }
    ok(StageNamed(L"run.msix", "Run1", Good, &R) && R.state == APPXSVC_STATE_COMPLETED, "W: stage: %lx %lu %lu\n", R.begin, R.state, R.error);
    g_tool_data = NULL;
    g_tool_len = 0;
    free(Data);
    ok(FirstRootEntry(Full, MAX_PATH), "W: no package\n");
    if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
    _snwprintf(Exe, _countof(Exe), L"%ls\\WindowsApps\\%ls\\app\\Tool.exe", Root, Full);
    _snwprintf(Command, _countof(Command), L"\"%ls\" AppxQuotaPost hold", Exe);
    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        ok(0, "W: the program of the staged package does not start: %lu (%ls)\n", GetLastError(), Exe);
        EmptyRoot();
        return;
    }
    Sleep(1500);
    ok(WaitForSingleObject(Info.hProcess, 0) == WAIT_TIMEOUT, "W: the program ended by itself\n");
    ok(PlantAsSystemMode(L"old", Full), "W: old\n");
    StopIt(Service);
    ok(StartIt(Service), "W: the service does not start\n");
    Sleep(10000);
    ok(WaitForSingleObject(Info.hProcess, 0) == WAIT_TIMEOUT, "W: the running program was ended by the sweep\n");
    /* the directory of a running program can be moved, as on Windows (rename of the parent of a running image is allowed on NTFS and FAT, measured in
     * kopus18 DIR-RENAME-INUSE.md): the sweep removes the package while the program runs and leaves the program alone; the moved image keeps running
     * from the staging directory and is deleted after it ends. What Windows' own deployment stack does here is VERIFY ON ORACLE. */
    ok(RootCount() == 0, "W: the package directory is still in WindowsApps (%lu)\n", RootCount());
    ok(RecordState(Full) == 0, "W: the record is still there (state %lu)\n", RecordState(Full));
    ok(StagingCount() == 1, "W: %lu entries in the staging directory while the program runs, expected 1\n", StagingCount());
    ok(GetFileAttributesW(Exe) == INVALID_FILE_ATTRIBUTES, "W: Tool.exe is still at its old path\n");
    Note("W: while the program runs: root %lu, record state %lu, staging %lu, Tool.exe %s\n", RootCount(), RecordState(Full), StagingCount(), GetFileAttributesW(Exe) == INVALID_FILE_ATTRIBUTES ? "gone" : "there");
    TerminateProcess(Info.hProcess, 0);
    WaitForSingleObject(Info.hProcess, 10000);
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    StopIt(Service);
    ok(StartIt(Service), "W: the service does not start after the program ended\n");
    for (i = 0; i < 60 && (RootCount() || RecordState(Full)); i++) Sleep(500);
    ok(RootCount() == 0 && RecordState(Full) == 0, "W: the package is still there after the program ended and the service restarted (root %lu, state %lu)\n", RootCount(), RecordState(Full));
    for (i = 0; i < 40 && StagingCount(); i++) Sleep(500);
    ok(StagingCount() == 0, "W: %lu entries stay in the staging directory after the program ended and the service restarted\n", StagingCount());
    StopIt(Service);
    EmptyRoot();
}

/* row 4, cell (b): a handle open on a file or a directory inside the package: the file system refuses to move the package directory (measured, same as
 * Windows), so the sweep leaves the package alone and retries at the next service start; nothing is half removed. */
static void HeldRow(SC_HANDLE Service, const struct signer *Good, BOOL Directory)
{
    struct result R;
    WCHAR Full[MAX_PATH], Held[MAX_PATH], Root[MAX_PATH];
    const char *What = Directory ? "H2" : "H1";
    HANDLE Handle;
    DWORD i;

    EmptyRoot();
    ok(StageNamed(Directory ? L"held2.msix" : L"held1.msix", Directory ? "Held2" : "Held1", Good, &R) && R.state == APPXSVC_STATE_COMPLETED,
       "%s: stage: %lx %lu %lu\n", What, R.begin, R.state, R.error);
    ok(FirstRootEntry(Full, MAX_PATH), "%s: no package\n", What);
    if (!GetEnvironmentVariableW(L"ProgramFiles", Root, MAX_PATH)) wcscpy(Root, L"C:\\Program Files");
    _snwprintf(Held, _countof(Held), L"%ls\\WindowsApps\\%ls\\app%ls", Root, Full, Directory ? L"" : L"\\Tool.exe");
    Handle = CreateFileW(Held, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, Directory ? FILE_FLAG_BACKUP_SEMANTICS : 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "%s: open of %ls: %lu\n", What, Held, GetLastError());
    ok(PlantAsSystemMode(L"old", Full), "%s: old\n", What);
    StopIt(Service);
    ok(StartIt(Service), "%s: the service does not start\n", What);
    Sleep(10000);
    ok(RootCount() == 1, "%s: the package directory was moved or removed while a handle is open in it (root %lu)\n", What, RootCount());
    ok(RecordState(Full) == 2, "%s: the record is not in the state of a removal to retry (state %lu, expected 2)\n", What, RecordState(Full));
    ok(StagingCount() == 0, "%s: %lu entries in the staging directory, nothing may be half removed\n", What, StagingCount());
    ok(GetFileAttributesW(Held) != INVALID_FILE_ATTRIBUTES, "%s: the held path is gone\n", What);
    Note("%s: with the handle open: root %lu, record state %lu, staging %lu\n", What, RootCount(), RecordState(Full), StagingCount());
    if (Handle != INVALID_HANDLE_VALUE) CloseHandle(Handle);
    StopIt(Service);
    ok(StartIt(Service), "%s: the service does not start after the handle was closed\n", What);
    for (i = 0; i < 60 && (RootCount() || RecordState(Full)); i++) Sleep(500);
    ok(RootCount() == 0 && RecordState(Full) == 0, "%s: the package is still there after the handle was closed and the service restarted (root %lu, state %lu)\n", What, RootCount(), RecordState(Full));
    ok(StagingCount() == 0, "%s: %lu entries stay in the staging directory\n", What, StagingCount());
    StopIt(Service);
    EmptyRoot();
}

/* row 5: how many files a package may have. The parser takes 1048576 entries and a 64 MiB directory (appxpkg.c MAX_ENTRIES and
 * MAX_DIRECTORY_SIZE, writer APPXW_MAX_FILES); here: what a package of many small files costs, and what it is charged */
static void ManyRow(const struct signer *Good, DWORD Files)
{
    struct result R, Gone;
    WCHAR Full[MAX_PATH];
    DWORD Start, Took, Removed;
    char Id[32];

    EmptyRoot();
    g_extra_files = Files;
    sprintf(Id, "Many%lu", Files);
    {
        WCHAR Path[MAX_PATH];
        char Name[48];

        sprintf(Name, "Test.%s", Id);
        Start = GetTickCount();
        ok(make_package(L"many.msix", "CN=Appx stage test signer", "Test.App", Name, 0, Good, Path), "M: package of %lu files\n", Files);
        Note("M: %lu files: make and sign %lu ms\n", Files, GetTickCount() - Start);
        g_extra_files = 0;
        Start = GetTickCount();
        g_wait_final_ms = 300000; /* waits until the state is final, for about 5 minutes: load is not a failure, a wait that ends early is */
        g_wait_waits = g_wait_early = g_wait_early_ms = 0;
        Run(NULL, APPXSVC_OP_STAGE, Path, &R);
        g_wait_final_ms = 0;
        Took = GetTickCount() - Start;
    }
    ok(g_wait_early == 0, "M: %lu of %lu waits of the stage returned a state that is not final after only %lu ms of 60000 (total %lu ms)\n", g_wait_early, g_wait_waits, g_wait_early_ms, Took);
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "M: stage of %lu files took %lu ms: begin %lx state %lu error %lx extended %lx\n", Files, Took, R.begin, R.state, R.error, R.extended);
    Note("M: %lu files: stage %lu ms\n", Files, Took);
    trace("M: %lu files: stage %lu ms in %lu waits\n", Files, Took, g_wait_waits);
    if (R.state == APPXSVC_STATE_COMPLETED && FirstRootEntry(Full, MAX_PATH))
    {
        WCHAR Path[700];
        HKEY Key;
        ULONGLONG Bytes = 0;
        DWORD Size = sizeof(Bytes), Type;

        _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages\\%ls", Full);
        Path[_countof(Path) - 1] = 0;
        if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key))
        {
            if (RegQueryValueExW(Key, L"StagedBytes", NULL, &Type, (BYTE *)&Bytes, &Size) || Type != REG_QWORD) Bytes = 0;
            RegCloseKey(Key);
        }
        Note("M: %lu files are charged %I64u bytes\n", Files, Bytes);
        /* the charge is not only the payload: each file also costs its share of the file table (a name and a hash), so it grows with the file count */
        ok(Bytes >= Files * 16ULL && Bytes < 1024ULL * 1024 + Files * 512ULL, "M: charged %I64u bytes for %lu one-byte files\n", Bytes, Files);
        Start = GetTickCount();
        Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Full, &Gone);
        Removed = GetTickCount() - Start;
        Note("M: remove %lu ms\n", Removed);
        ok(Gone.begin == 0 && Gone.state == APPXSVC_STATE_COMPLETED, "M: remove: %lx %lu\n", Gone.begin, Gone.state);
    }
    EmptyRoot();
}

/* row 6: the first operation after a start of the service with many old staged packages */
static void SweepTimeRow(SC_HANDLE Service, const struct signer *Good, DWORD Count)
{
    struct result R;
    DWORD i, t0, Idle, Busy, First = 0, SweepEnd = 0;
    char Id[32];
    WCHAR Path[MAX_PATH];

    EmptyRoot();
    StopIt(Service);
    ok(StartIt(Service), "T: the service does not start\n");
    Sleep(3000);
    /* control: the same operation with nothing to sweep, 2.5 s after the start */
    StopIt(Service);
    ok(StartIt(Service), "T: the service does not start\n");
    Sleep(2500);
    make_package(L"tc.msix", "CN=Appx stage test signer", "Test.App", "Test.TimeC", 0, Good, Path);
    t0 = GetTickCount();
    Run(NULL, APPXSVC_OP_STAGE, Path, &R);
    Idle = GetTickCount() - t0;
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "T: control stage: %lx %lu %lu\n", R.begin, R.state, R.error);
    EmptyRoot();
    for (i = 0; i < Count; i++)
    {
        sprintf(Id, "Test.Time%02lu", i);
        make_package(L"tm.msix", "CN=Appx stage test signer", "Test.App", Id, 0, Good, Path);
        Run(NULL, APPXSVC_OP_STAGE, Path, &R);
        if (R.state != APPXSVC_STATE_COMPLETED) { ok(0, "T: stage %lu: %lx %lu %lu\n", i, R.begin, R.state, R.error); break; }
    }
    ok(RootCount() == Count, "T: %lu packages staged, expected %lu\n", RootCount(), Count);
    ok(PlantAsSystemMode(L"oldall", NULL), "T: records not changed\n");
    StopIt(Service);
    ok(StartIt(Service), "T: the service does not start\n");
    t0 = GetTickCount();
    /* poll for the first removal and send an operation at that moment: it meets the sweep */
    for (i = 0; i < 1000 && RootCount() == Count; i++) Sleep(10);
    First = GetTickCount() - t0;
    make_package(L"tb.msix", "CN=Appx stage test signer", "Test.App", "Test.TimeB", 0, Good, Path);
    {
        DWORD t1 = GetTickCount();

        Run(NULL, APPXSVC_OP_STAGE, Path, &R);
        Busy = GetTickCount() - t1;
    }
    ok(R.begin == 0 && R.state == APPXSVC_STATE_COMPLETED, "T: stage during the sweep: %lx %lu %lu\n", R.begin, R.state, R.error);
    for (i = 0; i < 240 && RootCount() > 1; i++) Sleep(100);
    SweepEnd = GetTickCount() - t0;
    Note("T: %lu old packages: first removal %lu ms after the start, an operation sent then took %lu ms (control without a sweep: %lu ms), root has %lu entries %lu ms after the start\n", Count, First, Busy, Idle, RootCount(), SweepEnd);
    ok(RootCount() == 1, "T: %lu entries in the root after the sweep, expected only the new package\n", RootCount());
    ok(Busy < 30000, "T: the first operation after the start took %lu ms\n", Busy);
    StopIt(Service);
    EmptyRoot();
}

/* row 7: the handles of the service do not grow with refused stages. The path that leaked (a worker token that was made and found unsafe)
 * cannot be reached from outside: the token comes from a LocalService logon and is never an administrator's or SYSTEM's. What the row shows is
 * that the refusals that can be reached (a package nothing signed, a package whose block map does not match) leave the count where it was. */
static DWORD ServiceHandles(SC_HANDLE Service)
{
    SERVICE_STATUS_PROCESS Status;
    DWORD Needed, Count = 0;
    HANDLE Process;

    if (!QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (BYTE *)&Status, sizeof(Status), &Needed) || !Status.dwProcessId) return 0;
    Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Status.dwProcessId);
    if (!Process)
    {
        HANDLE Self;
        TOKEN_PRIVILEGES Privileges;

        /* a SYSTEM service is opened by an administrator with SeDebugPrivilege */
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Self))
        {
            Privileges.PrivilegeCount = 1;
            Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &Privileges.Privileges[0].Luid);
            AdjustTokenPrivileges(Self, FALSE, &Privileges, 0, NULL, NULL);
            CloseHandle(Self);
        }
        Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Status.dwProcessId);
    }
    if (!Process) return 0;
    if (!GetProcessHandleCount(Process, &Count)) Count = 0;
    CloseHandle(Process);
    return Count;
}

static DWORD g_rounds = 120;
static DWORD g_variant;     /* 1: only unsigned packages, 2: only packages with a damaged block, 3: a good package that is removed again, 0: the first two alternately */

static void HandleRow(SC_HANDLE Service, const struct signer *Good)
{
    struct result R;
    WCHAR Path[MAX_PATH];
    DWORD i, Before, After, Refused = 0;
    const DWORD Rounds = g_rounds;

    EmptyRoot();
    ok(StartIt(Service), "H: the service does not start\n");
    /* warm-up: the first refusal of each kind makes the service allocate what it keeps (the count of a fresh service grows by about 18 over the first refusals and then stays: 106 in every run) */
    for (i = 0; i < 40; i++)
    {
        make_package(L"hd.msix", "CN=Appx stage test signer", "Test.App", "Test.Hd", (i & 1) ? 1 : 0, (i & 1) ? Good : NULL, Path);
        Run(NULL, APPXSVC_OP_STAGE, Path, &R);
    }
    Before = ServiceHandles(Service);
    ok(Before != 0, "H: the handle count of the service cannot be read: %lu\n", GetLastError());
    for (i = 0; i < Rounds; i++)
    {
        BOOL Damaged = g_variant == 2 || (!g_variant && (i & 1));

        make_package(L"hd.msix", "CN=Appx stage test signer", "Test.App", "Test.Hd", Damaged ? 1 : 0, Damaged || g_variant == 3 ? Good : NULL, Path);
        Run(NULL, APPXSVC_OP_STAGE, Path, &R);
        if (R.begin || R.state == APPXSVC_STATE_ERROR) Refused++;
        else if (g_variant == 3) { WCHAR Left[MAX_PATH]; struct result Gone; if (FirstRootEntry(Left, MAX_PATH)) Run(NULL, APPXSVC_OP_REMOVE_ALL_USERS, Left, &Gone); Refused++; }
    }
    After = ServiceHandles(Service);
    Note("H: %lu stages, %lu refused; handles of the service %lu before, %lu after\n", Rounds, Refused, Before, After);
    Note("H: variant %lu\n", g_variant);
    ok(Refused == Rounds, "H: %lu of %lu stages were refused\n", Refused, Rounds);
    ok(After <= Before + 8, "H: the service's handles grew from %lu to %lu over %lu refused stages\n", Before, After, Rounds);
    ok(RootCount() == 0, "H: %lu entries in the root after the refusals\n", RootCount());
    EmptyRoot();
}

/* most rows end by stopping the service: the next row runs against a running one */
static void ServiceUp(SC_HANDLE Service, const char *Row)
{
    ok(StartIt(Service), "the service did not start before the %s row: %lu\n", Row, GetLastError());
}

START_TEST(AppxQuotaPost)
{
    HMODULE Mssign = LoadLibraryW(L"mssign32.dll");
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service = NULL;
    struct signer Good;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    DWORD i;
    BOOL All = argc < 3 || !strcmp(argv[2], "all");
    DWORD Many = 20000;

    if (argc >= 3 && !strcmp(argv[2], "hold"))
    {
        Sleep(300000);
        return;
    }
    if (argc >= 6 && !strcmp(argv[2], "plant"))
    {
        WCHAR Mode[32], Full[MAX_PATH], Result[MAX_PATH];
        HANDLE File;
        DWORD Written;
        BOOL Done;

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Mode, 32);
        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Full, MAX_PATH);
        MultiByteToWideChar(CP_ACP, 0, argv[5], -1, Result, MAX_PATH);
        if (!ResultArmed(Result)) return;
        Done = PlantMode(Mode, Full);
        File = CreateFileW(Result, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (File != INVALID_HANDLE_VALUE) { WriteFile(File, Done ? "1" : "0", 1, &Written, NULL); CloseHandle(File); }
        return;
    }
    if (argc < 2 || _stricmp(argv[1], "AppxQuotaPost"))
    {
        skip("AppxQuotaPost changes the machine's records: it runs only when it is named on the command line\n");
        return;
    }
    pSignerSign = Mssign ? (PFN_SignerSign)GetProcAddress(Mssign, "SignerSign") : NULL;
    if (!pSignerSign || !Manager) { skip("no mssign32 or no service manager\n"); return; }
    if (!IsElevatedAdministrator()) { skip("an elevated administrator is needed\n"); return; }
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP);
    ok(Service != NULL, "OpenService: %lu\n", GetLastError());
    if (!Service) return;
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));
    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 64, L"appxqp-%lx", GetTickCount());
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;WD)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL);
    ok(CreateDirectoryW(g_dir, &Sa), "CreateDirectory(%ls): %lu\n", g_dir, GetLastError());
    LocalFree(Sa.lpSecurityDescriptor);
    if (!make_signer(&Good, L"CN=Appx stage test signer", FALSE, TRUE)) { ok(0, "no certificate: %lu\n", GetLastError()); return; }
    ok(StartIt(Service), "the service did not start: %lu\n", GetLastError());
    /* a task of a run that was killed must not be there */
    ok(TaskGone(L"NitroQuotaPost"), "the task NitroQuotaPost of an earlier run is still there\n");
    if (argc >= 4) Many = (DWORD)atol(argv[3]);
    if (All || !strcmp(argv[2], "upgrade")) UpgradeRows(Service, &Good);
    if (All || !strcmp(argv[2], "filtered")) { ServiceUp(Service, "filtered"); FilteredRow(&Good); }
    if (All || !strcmp(argv[2], "running")) { ServiceUp(Service, "running"); RunningRow(Service, &Good); }
    if (All || !strcmp(argv[2], "held")) { ServiceUp(Service, "held"); HeldRow(Service, &Good, FALSE); }
    if (All || !strcmp(argv[2], "heldd")) { ServiceUp(Service, "heldd"); HeldRow(Service, &Good, TRUE); }
    if (All || !strcmp(argv[2], "many")) { ServiceUp(Service, "many"); ManyRow(&Good, Many); }
    if (All || !strcmp(argv[2], "time")) { ServiceUp(Service, "time"); SweepTimeRow(Service, &Good, 64); }
    if (All || !strcmp(argv[2], "handles")) { ServiceUp(Service, "handles"); if (argc >= 4 && !strcmp(argv[2], "handles")) { g_variant = (DWORD)atol(argv[3]); if (argc >= 5) g_rounds = (DWORD)atol(argv[4]); } HandleRow(Service, &Good); }
    StartIt(Service);
    ok(TaskGone(L"NitroQuotaPost"), "the task NitroQuotaPost is still there at the end\n");
    free_signer(&Good);
}
