/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     appx_apitest: deployment calls (Windows.Management.Deployment.PackageManager through its raw
 *              interfaces), two throw-away standard users, policy values and cleanup
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The vtable positions are those of the public IDL (sdk/include/psdk/windows.management.deployment.idl) and,
 * for IPackageManager6 / IPackageManager8, of dll/win32/appxdeploymentclient. A call made as a standard user
 * runs in a second process of this program (CreateProcessWithLogonW, test "AppxWorker"): the job and the
 * result travel through files in the work directory; no password is ever put on a command line.
 */

#include "appxlib.h"
#include <objbase.h>
#include <initguid.h>
#include <stdarg.h>

typedef struct IObj IObj;
struct IObj { void **lpVtbl; };
#define M(o, i, T) ((T)((o)->lpVtbl[i]))

typedef HRESULT (STDMETHODCALLTYPE *FN_QI)(IObj *, REFIID, void **);
typedef ULONG (STDMETHODCALLTYPE *FN_REL)(IObj *);
typedef HRESULT (STDMETHODCALLTYPE *FN_ACT)(IObj *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_STR_OUT)(IObj *, PVOID, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_ADD)(IObj *, IObj *, IObj *, DWORD, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_STAGE)(IObj *, IObj *, IObj *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_REMOVE_OPT)(IObj *, PVOID, DWORD, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_FIND_SID_FAMILY)(IObj *, PVOID, PVOID, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_PUT)(IObj *, void *);
typedef HRESULT (STDMETHODCALLTYPE *FN_INT)(IObj *, int *);
typedef HRESULT (STDMETHODCALLTYPE *FN_HR)(IObj *, HRESULT *);
typedef HRESULT (STDMETHODCALLTYPE *FN_VOID)(IObj *);
typedef HRESULT (STDMETHODCALLTYPE *FN_RESULTS)(IObj *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *FN_HSTR)(IObj *, PVOID *);
typedef HRESULT (STDMETHODCALLTYPE *FN_GUID)(IObj *, GUID *);
typedef HRESULT (STDMETHODCALLTYPE *FN_BOOLEAN)(IObj *, BOOLEAN *);
typedef HRESULT (WINAPI *FN_ROGAF)(PVOID, REFIID, void **);
typedef HRESULT (WINAPI *FN_WCS)(LPCWSTR, UINT32, PVOID *);
typedef HRESULT (WINAPI *FN_WDS)(PVOID);
typedef LPCWSTR (WINAPI *FN_WGRB)(PVOID, UINT32 *);

DEFINE_GUID(IID_IAF_, 0x00000035, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_IAsyncInfo_, 0x00000036, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_IMarshal_, 0x00000003, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_IPM, 0x9a7d4b65, 0x5e8f, 0x4fc7, 0xa2, 0xe5, 0x7f, 0x69, 0x25, 0xcb, 0x8b, 0x53);
DEFINE_GUID(IID_IPM2, 0xf7aad08d, 0x0840, 0x46f2, 0xb5, 0xd8, 0xca, 0xd4, 0x76, 0x93, 0xa0, 0x95);
DEFINE_GUID(IID_IPM6, 0x0847e909, 0x53cd, 0x4e4f, 0x83, 0x2e, 0x57, 0xd1, 0x80, 0xf6, 0xe4, 0x47);
DEFINE_GUID(IID_IPM8, 0xb8575330, 0x1298, 0x4ee2, 0x80, 0xee, 0x7f, 0x65, 0x9c, 0x5d, 0x27, 0x82);
DEFINE_GUID(IID_IUriFactory, 0x44a9796f, 0x723e, 0x4fdf, 0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84);
DEFINE_GUID(IID_IIterablePackage, 0x69ad6aa7, 0x0c49, 0x5f27, 0xa5, 0xeb, 0xef, 0x4d, 0x59, 0x46, 0x7b, 0x6d);

static FN_ROGAF pRoGetActivationFactory;
static FN_WCS pWindowsCreateString;
static FN_WDS pWindowsDeleteString;
static FN_WGRB pWindowsGetStringRawBuffer;

extern void AppxBuildSetWork(const WCHAR *dir);

/* ---------------------------------------------------------------------------------------------- state */

static WCHAR g_work[MAX_PATH];
static BOOL g_inited, g_cleaned, g_debug;
static BOOL g_haveUsers;
static WCHAR g_pw[3][40];
static const WCHAR *g_user[3] = {L"", L"apxt1", L"apxt2"};
static WCHAR g_pkgFull[48][200], g_pkgFam[48][200];
static int g_npkg;
static DWORD g_pids[16];
static int g_npids;

#define MAXPOL 12
/* the time the deployment service is given to take up a policy value: the measured rows of Windows ran seconds after the write; this service reads
 * the value from the registry at every call, so a ReactOS service needs only the restart that follows */
#define POLICY_SETTLE_MS (is_reactos() ? 500 : 4000)
static struct { BOOL unlock; WCHAR value[64]; BOOL existed; DWORD old; } g_pol[MAXPOL];
static int g_npol;
static BOOL g_polKeyCreated[2];

const WCHAR *AppxWorkDir(void) { return g_work; }

/* ---------------------------------------------------------------------------------------------- init / cleanup */

static void del_tree(const WCHAR *dir)
{
    WCHAR pat[MAX_PATH], one[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    _snwprintf(pat, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!lstrcmpW(fd.cFileName, L".") || !lstrcmpW(fd.cFileName, L"..")) continue;
            _snwprintf(one, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) del_tree(one);
            else { SetFileAttributesW(one, FILE_ATTRIBUTE_NORMAL); DeleteFileW(one); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

static void remember_package(const WCHAR *full, const WCHAR *fam);

BOOL AppxInit(void)
{
    HMODULE combase;
    WCHAR win[MAX_PATH];
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = NULL;
    HRESULT hr;

    if (g_inited) return TRUE;
    combase = LoadLibraryW(L"combase.dll");
    if (!combase) return FALSE;
    pRoGetActivationFactory = (FN_ROGAF)GetProcAddress(combase, "RoGetActivationFactory");
    pWindowsCreateString = (FN_WCS)GetProcAddress(combase, "WindowsCreateString");
    pWindowsDeleteString = (FN_WDS)GetProcAddress(combase, "WindowsDeleteString");
    pWindowsGetStringRawBuffer = (FN_WGRB)GetProcAddress(combase, "WindowsGetStringRawBuffer");
    if (!pRoGetActivationFactory || !pWindowsCreateString || !pWindowsDeleteString || !pWindowsGetStringRawBuffer) return FALSE;
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return FALSE;

    GetWindowsDirectoryW(win, MAX_PATH);
    _snwprintf(g_work, MAX_PATH, L"%ls\\Temp\\AppxApitest", win);
    AppxBuildSetWork(g_work);
    del_tree(g_work);   /* leftovers of a killed earlier run */
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    /* every user reads and writes here: the standard users read the packages and write their results */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;GA;;;WD)", SDDL_REVISION_1, &sd, NULL)) return FALSE;
    sa.lpSecurityDescriptor = sd;
    if (!CreateDirectoryW(g_work, &sa)) { trace("AppxInit: creating %ls failed: %lu\n", g_work, GetLastError()); LocalFree(sd); return FALSE; }
    LocalFree(sd);
    if (GetEnvironmentVariableW(L"APPX_DEBUG", win, MAX_PATH))
    {
        WCHAR flag[MAX_PATH];
        HANDLE f;
        _snwprintf(flag, MAX_PATH, L"%ls\\debug.flag", g_work);
        f = CreateFileW(flag, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        g_debug = TRUE;
    }
    g_inited = TRUE;
    g_cleaned = FALSE;
    return TRUE;
}

static BOOL cleaning;

void AppxCleanup(void)
{
    int i;
    if (!g_inited || g_cleaned || cleaning) return;
    cleaning = TRUE;
    for (i = 0; i < g_npids; i++) AppxKillPid(g_pids[i]);
    g_npids = 0;
    for (i = 0; i < g_npkg; i++) AppxPurge(g_pkgFull[i], g_pkgFam[i]);
    g_npkg = 0;
    AppxPolicyReset();
    AppxCertCleanup();
    if (g_haveUsers)
    {
        for (i = 1; i <= 2; i++)
        {
            PSID sid = NULL;
            DWORD cbSid = 0, cbDom = 0;
            SID_NAME_USE use;
            WCHAR dom[256];
            LPWSTR sidText = NULL;
            LookupAccountNameW(NULL, g_user[i], NULL, &cbSid, dom, &cbDom, &use);
            sid = LocalAlloc(LPTR, cbSid ? cbSid : 1);
            cbDom = 256;
            if (sid && LookupAccountNameW(NULL, g_user[i], sid, &cbSid, dom, &cbDom, &use) && ConvertSidToStringSidW(sid, &sidText))
            {
                NetUserDel(NULL, g_user[i]);
                DeleteProfileW(sidText, NULL, NULL);
                LocalFree(sidText);
            }
            else NetUserDel(NULL, g_user[i]);
            if (sid) LocalFree(sid);
        }
        g_haveUsers = FALSE;
    }
    if (!g_debug) del_tree(g_work);
    g_cleaned = TRUE;
    g_inited = FALSE;
    cleaning = FALSE;
}

static void remember_package(const WCHAR *full, const WCHAR *fam)
{
    int i;
    if (!full || !fam) return;
    for (i = 0; i < g_npkg; i++) if (!lstrcmpW(g_pkgFull[i], full)) return;
    if (g_npkg < 48)
    {
        lstrcpynW(g_pkgFull[g_npkg], full, 200);
        lstrcpynW(g_pkgFam[g_npkg], fam, 200);
        g_npkg++;
    }
}

/* a package name goes into the cleanup list when its file is built */
void AppxNote(const WCHAR *full, const WCHAR *fam) { remember_package(full, fam); }

/* ---------------------------------------------------------------------------------------------- users */

static void make_password(WCHAR *pw)
{
    static const WCHAR A[] = L"abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    BYTE r[24];
    HCRYPTPROV p;
    int i;
    CryptAcquireContextW(&p, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    CryptGenRandom(p, sizeof(r), r);
    CryptReleaseContext(p, 0);
    for (i = 0; i < 20; i++) pw[i] = A[r[i] % (sizeof(A) / sizeof(WCHAR) - 1)];
    pw[20] = L'-'; pw[21] = L'9'; pw[22] = L'a'; pw[23] = L'Q'; pw[24] = 0;
}

BOOL AppxCreateUsers(void)
{
    int i;
    if (g_haveUsers) return TRUE;
    for (i = 1; i <= 2; i++)
    {
        USER_INFO_1 ui;
        DWORD err = 0;
        NET_API_STATUS st;
        make_password(g_pw[i]);
        memset(&ui, 0, sizeof(ui));
        ui.usri1_name = (LPWSTR)g_user[i];
        ui.usri1_password = g_pw[i];
        ui.usri1_priv = USER_PRIV_USER;
        ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
        st = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err);
        if (st == NERR_UserExists) { NetUserDel(NULL, g_user[i]); st = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err); }
        if (st != NERR_Success) return FALSE;
    }
    g_haveUsers = TRUE;
    return TRUE;
}

BOOL AppxHaveUsers(void) { return g_haveUsers; }

/* ---------------------------------------------------------------------------------------------- policies */

/* The deployment service (AppXSvc) is demand-start and may read its policy values only when it starts; the measured rows
 * ran minutes apart, so the service had stopped in between. Stop it after a policy change (it starts again with the next
 * call). Where the service does not exist nothing happens. */
static void restart_deployment_service(void)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SERVICE_STATUS st;
    int i;
    if (!scm) return;
    svc = OpenServiceW(scm, L"AppXSvc", SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc)
    {
        if (ControlService(svc, SERVICE_CONTROL_STOP, &st))
            for (i = 0; i < 60 && QueryServiceStatus(svc, &st) && st.dwCurrentState != SERVICE_STOPPED; i++) Sleep(500);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static const WCHAR *pol_key(BOOL unlock)
{
    return unlock ? L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock" : L"SOFTWARE\\Policies\\Microsoft\\Windows\\Appx";
}

void AppxPolicy(BOOL unlockKey, const WCHAR *value, DWORD data)
{
    HKEY k;
    DWORD type, cb = sizeof(DWORD), old = 0, disp;
    int i;
    BOOL known = FALSE;
    LONG r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, pol_key(unlockKey), 0, NULL, 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, NULL, &k, &disp);
    if (r) { trace("policy key %ls: error %ld\n", pol_key(unlockKey), r); return; }
    if (disp == REG_CREATED_NEW_KEY) g_polKeyCreated[unlockKey ? 1 : 0] = TRUE;
    for (i = 0; i < g_npol; i++) if (g_pol[i].unlock == unlockKey && !lstrcmpW(g_pol[i].value, value)) known = TRUE;
    if (!known && g_npol < MAXPOL)
    {
        g_pol[g_npol].unlock = unlockKey;
        lstrcpynW(g_pol[g_npol].value, value, 64);
        g_pol[g_npol].existed = RegQueryValueExW(k, value, NULL, &type, (BYTE *)&old, &cb) == ERROR_SUCCESS && type == REG_DWORD;
        g_pol[g_npol].old = old;
        g_npol++;
    }
    r = RegSetValueExW(k, value, 0, REG_DWORD, (BYTE *)&data, sizeof(data));
    if (r) trace("policy value %ls: error %ld\n", value, r);
    RegCloseKey(k);
    /* the measured rows ran seconds after the value was written (PowerShell start): the deployment service picks a
     * policy value up through a change notification, not on the next call */
    Sleep(POLICY_SETTLE_MS);
    restart_deployment_service();
}

void AppxPolicyReset(void)
{
    int i;
    for (i = 0; i < g_npol; i++)
    {
        HKEY k;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, pol_key(g_pol[i].unlock), 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k)) continue;
        if (g_pol[i].existed) RegSetValueExW(k, g_pol[i].value, 0, REG_DWORD, (BYTE *)&g_pol[i].old, sizeof(DWORD));
        else RegDeleteValueW(k, g_pol[i].value);
        RegCloseKey(k);
    }
    if (g_npol) { Sleep(POLICY_SETTLE_MS); restart_deployment_service(); }
    g_npol = 0;
    for (i = 0; i < 2; i++)
    {
        if (g_polKeyCreated[i])
        {
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, pol_key(i == 1), KEY_WOW64_64KEY, 0);
            g_polKeyCreated[i] = FALSE;
        }
    }
}

/* ---------------------------------------------------------------------------------------------- deployment */

static PVOID hs(const WCHAR *s)
{
    PVOID h = NULL;
    pWindowsCreateString(s, lstrlenW(s), &h);
    return h;
}

static IObj *factory(const WCHAR *cls, REFIID iid)
{
    PVOID h = hs(cls);
    IObj *f = NULL;
    HRESULT hr;
    if (!h) return NULL;
    hr = pRoGetActivationFactory(h, iid, (void **)&f);
    pWindowsDeleteString(h);
    return SUCCEEDED(hr) ? f : NULL;
}

static void dbg(const char *fmt, ...)
{
    WCHAR flag[MAX_PATH], log[MAX_PATH];
    char line[600];
    va_list a;
    HANDLE h;
    DWORD w;
    _snwprintf(flag, MAX_PATH, L"%ls\\debug.flag", g_work);
    if (GetFileAttributesW(flag) == INVALID_FILE_ATTRIBUTES) return;
    _snwprintf(log, MAX_PATH, L"%ls\\debug.txt", g_work);
    va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    h = CreateFileW(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, line, (DWORD)strlen(line), &w, NULL); CloseHandle(h); }
}

static IObj *g_pm;   /* the IPackageManager of this process */

static IObj *get_pm(void)
{
    IObj *af, *inst = NULL, *pm = NULL;
    if (g_pm) return g_pm;
    af = factory(L"Windows.Management.Deployment.PackageManager", &IID_IAF_);
    if (!af) return NULL;
    if (SUCCEEDED(M(af, 6, FN_ACT)(af, &inst)) && inst)
    {
        if (SUCCEEDED(M(inst, 0, FN_QI)(inst, &IID_IPM, (void **)&pm))) g_pm = pm;
        M(inst, 2, FN_REL)(inst);
    }
    M(af, 2, FN_REL)(af);
    return g_pm;
}

static IObj *make_uri(const WCHAR *path)
{
    WCHAR url[MAX_PATH + 16], *c;
    IObj *f = factory(L"Windows.Foundation.Uri", &IID_IUriFactory), *u = NULL;
    PVOID h;
    if (!f) return NULL;
    lstrcpyW(url, L"file:///");
    lstrcatW(url, path);
    for (c = url; *c; c++) if (*c == L'\\') *c = L'/';
    h = hs(url);
    M(f, 6, FN_STR_OUT)(f, h, &u);
    pWindowsDeleteString(h);
    M(f, 2, FN_REL)(f);
    return u;
}

typedef struct { void **vtbl; DEPLOY *d; } PROG;
typedef struct { int state; UINT32 percent; } DPROG;

static HRESULT STDMETHODCALLTYPE ph_qi(PROG *t, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_IMarshal_)) { *out = NULL; return E_NOINTERFACE; }
    *out = t;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE ph_addref(PROG *t) { return 2; }
static ULONG STDMETHODCALLTYPE ph_release(PROG *t) { return 1; }
static HRESULT STDMETHODCALLTYPE ph_invoke(PROG *t, IObj *op, DPROG p)
{
    DEPLOY *d = t->d;
    if (!d->progressCalls) d->firstState = p.state;
    else if ((DWORD)p.state == d->lastState && p.percent < d->lastPercent) d->monotonic = FALSE;
    d->lastState = p.state;
    d->lastPercent = p.percent;
    if (p.percent > d->maxPercent) d->maxPercent = p.percent;
    d->progressCalls++;
    return S_OK;
}
static void *ph_vtbl[] = {ph_qi, ph_addref, ph_release, ph_invoke};

static void own_sid(WCHAR *out, DWORD n)
{
    HANDLE tok;
    BYTE buf[256];
    DWORD len;
    LPWSTR s = NULL;
    out[0] = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len) && ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &s))
    {
        lstrcpynW(out, s, n);
        LocalFree(s);
    }
    CloseHandle(tok);
}


/* ---- execution aliases (R69 H16) ---- */

#ifndef FSCTL_GET_REPARSE_POINT
#define FSCTL_GET_REPARSE_POINT 0x000900A8
#endif
#ifndef FSCTL_SET_REPARSE_POINT
#define FSCTL_SET_REPARSE_POINT 0x000900A4
#endif

/* the reparse data of PATH (header included) into BUF; the length, 0 when it is not a reparse point or cannot be read */
static DWORD alias_read(const WCHAR *path, BYTE *buf, DWORD size)
{
    DWORD got = 0;
    HANDLE h = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, size, &got, NULL)) got = 0;
    CloseHandle(h);
    return got;
}

/* tag, version and the strings of alias reparse data; the number of strings found */
static DWORD alias_parse(const BYTE *buf, DWORD len, DWORD *tag, DWORD *version, WCHAR strings[4][320])
{
    DWORD pos, n = 0;

    *tag = *version = 0;
    if (len < 12) return 0;
    *tag = *(const DWORD *)buf;
    *version = *(const DWORD *)(buf + 8);
    for (pos = 12; n < 4 && pos + 2 <= len; n++)
    {
        const WCHAR *w = (const WCHAR *)(buf + pos);
        DWORD i = 0;

        while (pos + (i + 1) * 2 <= len && w[i]) i++;
        if (pos + (i + 1) * 2 > len) break;
        lstrcpynW(strings[n], w, 320);
        pos += (i + 1) * 2;
    }
    return n;
}

static void alias_dir(WCHAR *out)
{
    WCHAR local[MAX_PATH];

    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) local[0] = 0;
    _snwprintf(out, MAX_PATH, L"%ls\\Microsoft\\WindowsApps", local);
}

static void alias_op(DEPLOY_OP op, const WCHAR *arg, DEPLOY *d)
{
    WCHAR dir[MAX_PATH], file[MAX_PATH * 2], twin[MAX_PATH * 2], name[100], fam[200], mode = 0;
    const WCHAR *p = arg, *bar;
    BYTE buf[2048], buf2[2048];
    DWORD len, len2;

    if (op == OP_ALIAS_START) { mode = arg[0]; p = arg + 2; }
    bar = wcschr(p, L'|');
    if (!bar) return;
    lstrcpynW(name, p, (int)(bar - p) + 1);
    lstrcpynW(fam, bar + 1, 200);
    alias_dir(dir);
    _snwprintf(file, _countof(file), L"%ls\\%ls", dir, name);
    _snwprintf(twin, _countof(twin), L"%ls\\%ls\\%ls", dir, fam, name);

    if (op == OP_ALIAS)
    {
        WIN32_FILE_ATTRIBUTE_DATA data;
        HANDLE h;
        WCHAR f2[320];

        d->alAttr = GetFileAttributesW(file);
        if (GetFileAttributesExW(file, GetFileExInfoStandard, &data)) d->alSize = data.nFileSizeLow;
        h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        d->alOpenErr = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        len = alias_read(file, buf, sizeof(buf));
        if (len) d->alStrings = alias_parse(buf, len, &d->alTag, &d->alVersion, d->als);
        d->alTwinAttr = GetFileAttributesW(twin);
        len2 = alias_read(twin, buf2, sizeof(buf2));
        if (len2)
        {
            DWORD v;
            WCHAR s2[4][320];
            alias_parse(buf2, len2, &d->alTwinTag, &v, s2);
            d->alTwinSame = len == len2 && !memcmp(buf, buf2, len);
        }
        _snwprintf(f2, _countof(f2), L"%ls\\%ls", dir, fam);
        d->alDirAttr = GetFileAttributesW(f2);
        d->callHr = d->code = S_OK;
        d->done = TRUE;
        return;
    }
    /* OP_ALIAS_START 'r': start the shared copy that 'w' made (as this caller, whoever it is); 'D': delete it */
    if (op == OP_ALIAS_START && (mode == 'r' || mode == 'D' || mode == '1' || mode == '2' || mode == 'x' || mode == '3' || mode == '4'))
    {
        WCHAR shared[MAX_PATH * 2], cmd[MAX_PATH * 3];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        HANDLE imp = NULL;

        GetWindowsDirectoryW(shared, MAX_PATH);
        lstrcatW(shared, L"\\Temp\\AppxApitest\\shared_alias.exe");
        if (mode == 'D') { DeleteFileW(shared); d->callHr = d->code = S_OK; d->done = TRUE; return; }
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
        _snwprintf(cmd, _countof(cmd), L"\"%ls\" AppxHold", shared);
        if (mode == '1' || mode == '2')
        {
            /* a plain CreateProcess while this thread impersonates the other test user: the new process gets THIS process's token */
            int who = mode - '0';

            if (!g_haveUsers || !LogonUserW((LPWSTR)g_user[who], L".", g_pw[who], LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &imp) ||
                !ImpersonateLoggedOnUser(imp))
            {
                d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
                if (imp) CloseHandle(imp);
                d->done = TRUE;
                return;
            }
        }
        else if (mode == '3' || mode == '4')
        {
            /* review rows: as '1'/'2', but the impersonation token object grants everyone access, so the impersonated user can
             * open and query it (an older lookup that asked the thread's token could then read that user's registration) */
            int who = mode - '2';
            HANDLE prim = NULL;
            SECURITY_ATTRIBUTES tsa = { sizeof(tsa), NULL, FALSE };

            if (!g_haveUsers || !LogonUserW((LPWSTR)g_user[who], L".", g_pw[who], LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &prim) ||
                !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &tsa.lpSecurityDescriptor, NULL) ||
                !DuplicateTokenEx(prim, TOKEN_ALL_ACCESS, &tsa, SecurityImpersonation, TokenImpersonation, &imp) ||
                !SetThreadToken(NULL, imp))
            {
                d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
                if (imp) CloseHandle(imp);
                if (prim) CloseHandle(prim);
                if (tsa.lpSecurityDescriptor) LocalFree(tsa.lpSecurityDescriptor);
                d->done = TRUE;
                return;
            }
            CloseHandle(prim);
            LocalFree(tsa.lpSecurityDescriptor);
        }
        else if (mode == 'x')
        {
            /* a 32-bit caller (the WoW64 command interpreter) starts the copy; it waits for it, so it is alive while the program runs */
            WCHAR win[MAX_PATH];

            GetWindowsDirectoryW(win, MAX_PATH);
            _snwprintf(cmd, _countof(cmd), L"%ls\\SysWOW64\\cmd.exe /c \"\"%ls\" AppxHold\"", win, shared);
        }
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        {
            d->pid = pi.dwProcessId; d->callHr = d->code = S_OK;
            if (mode == 'x')
            {
                DWORD ec = 0;

                Sleep(2000);
                if (!GetExitCodeProcess(pi.hProcess, &ec) || ec != 259)
                {
                    d->pid = 0; d->callHr = d->code = HRESULT_FROM_WIN32(ERROR_CANT_ACCESS_FILE);
                }
            }
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        else d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
        if (imp)
        {
            /* review row: the thread impersonates the same user at the same level after the call (fe[0]: 1 yes, 2 another
             * user or level, 3 no thread token) */
            HANDLE now = NULL;
            BYTE u1[256], u2[256];
            DWORD len, lvl = 0;

            d->fe[0] = 3;
            if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &now))
            {
                d->fe[0] = 2;
                if (GetTokenInformation(now, TokenUser, u1, sizeof(u1), &len) && GetTokenInformation(imp, TokenUser, u2, sizeof(u2), &len) &&
                    EqualSid(((TOKEN_USER *)u1)->User.Sid, ((TOKEN_USER *)u2)->User.Sid) &&
                    GetTokenInformation(now, TokenImpersonationLevel, &lvl, sizeof(lvl), &len) && lvl == SecurityImpersonation)
                    d->fe[0] = 1;
                CloseHandle(now);
            }
            RevertToSelf(); CloseHandle(imp);
        }
        d->done = TRUE;
        return;
    }
    /* OP_ALIAS_START: a copy of the alias in a scratch folder of the caller */
    {
        WCHAR scratch[MAX_PATH], copy[MAX_PATH * 2], plain[MAX_PATH * 2], me[MAX_PATH], cmd[MAX_PATH * 3], strings[4][320];
        BYTE out[2048];
        DWORD tag, version, n, used = 0, i;
        HANDLE h;
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;

        len = alias_read(file, buf, sizeof(buf));
        n = len ? alias_parse(buf, len, &tag, &version, strings) : 0;
        if (n < 4) { d->callHr = d->code = HRESULT_FROM_WIN32(ERROR_NOT_FOUND); d->done = TRUE; return; }
        if (!GetTempPathW(MAX_PATH, scratch)) return;
        lstrcatW(scratch, L"appx_alias_scratch");
        CreateDirectoryW(scratch, NULL);
        _snwprintf(copy, _countof(copy), L"%ls\\%ls", scratch, name);
        _snwprintf(plain, _countof(plain), L"%ls\\plain.exe", scratch);
        if (mode == 'w')
        {
            /* 'w': the copy goes to the folder every user reads (and the test starts it as other users) */
            GetWindowsDirectoryW(copy, MAX_PATH);
            lstrcatW(copy, L"\\Temp\\AppxApitest\\shared_alias.exe");
        }
        GetModuleFileNameW(NULL, me, MAX_PATH);
        if (mode == 'o')
        {
            CopyFileW(me, plain, FALSE);
            lstrcpynW(strings[2], plain, 320);
        }
        else if (mode == 'f')
            lstrcpyW(strings[0], L"Orm5.Nope_0p58frx9e3epj"), lstrcpyW(strings[1], L"Orm5.Nope_0p58frx9e3epj!App0");
        else if (mode == 'u' || mode == 'l' || mode == 'a' || mode == 't' || mode == 'd')
        {
            /* the real target with one flaw each: "x\..\..\..\.." climbing out to a copy of this program ('u'), the same with
             * forward slashes ('l'), a stream suffix ('a'), a trailing dot ('t'), a "\\?\" prefix ('d') */
            WCHAR *root = wcsstr(strings[2], L"\\WindowsApps\\"), *cut = NULL;
            WCHAR t[320];

            if (root) cut = wcschr(root + 13, L'\\');
            if (!cut) { d->callHr = d->code = HRESULT_FROM_WIN32(ERROR_NOT_FOUND); d->done = TRUE; return; }
            if (mode == 'u' || mode == 'l')
            {
                *cut = 0;
                CopyFileW(me, plain, FALSE);
                /* the scratch folder is below the temp folder of the caller; climb to the drive root and walk down to it */
                _snwprintf(t, _countof(t), mode == 'u' ? L"%ls\\x\\..\\..\\..\\..\\%ls" : L"%ls\\x/../../../../%ls", strings[2], plain + 3);
                lstrcpynW(strings[2], t, 320);
            }
            else if (mode == 'a') lstrcatW(strings[2], L":s");
            else if (mode == 't') lstrcatW(strings[2], L".");
            else { _snwprintf(t, _countof(t), L"\\\\?\\%ls", strings[2]); lstrcpynW(strings[2], t, 320); }
        }
        /* the data again: header, version 3, the four strings */
        memset(out, 0, sizeof(out));
        *(DWORD *)out = 0x8000001B;
        *(DWORD *)(out + 8) = 3;
        for (i = 0; i < 4; i++)
        {
            DWORD bytes = (lstrlenW(strings[i]) + 1) * 2;
            memcpy(out + 12 + used, strings[i], bytes);
            used += bytes;
        }
        *(WORD *)(out + 4) = (WORD)(4 + used);
        DeleteFileW(copy);
        h = CreateFileW(copy, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) { d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError()); d->done = TRUE; return; }
        if (!DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, out, 8 + 4 + used, NULL, 0, &n, NULL))
        {
            d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(h); DeleteFileW(copy); d->done = TRUE; return;
        }
        CloseHandle(h);
        if (mode == 'w') { d->callHr = d->code = S_OK; d->done = TRUE; return; }
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
        _snwprintf(cmd, _countof(cmd), L"\"%ls\" AppxHold", copy);
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        {
            d->pid = pi.dwProcessId; d->callHr = d->code = S_OK;
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        else d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
        DeleteFileW(copy);
        d->done = TRUE;
    }
}

static void local_op(DEPLOY_OP op, const WCHAR *arg, DWORD opts, DWORD cancelMs, DEPLOY *d)
{
    IObj *pm = get_pm(), *uri = NULL, *async = NULL, *info = NULL, *res = NULL, *pm2 = NULL, *pmx = NULL;
    PVOID str = NULL;
    HRESULT hr = E_FAIL;
    PROG ph;
    DWORD t0 = GetTickCount(), cancelled = 0;

    memset(d, 0, sizeof(*d));
    d->monotonic = TRUE;
    d->statusAfterCancel = -1;
    d->callHr = E_FAIL;
    if (op == OP_FILEOPS)
    {
        WCHAR dir[MAX_PATH], f[MAX_PATH], *sl;
        HANDLE h;
        lstrcpynW(dir, arg, MAX_PATH);
        sl = wcsrchr(dir, L'\\');
        if (sl) *sl = 0;
        h = CreateFileW(arg, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        d->fe[0] = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = CreateFileW(arg, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        d->fe[1] = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        _snwprintf(f, MAX_PATH, L"%ls\\appx_apitest_new.txt", dir);
        h = CreateFileW(f, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        d->fe[2] = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(f); }
        _snwprintf(f, MAX_PATH, L"%ls\\appx_apitest_newdir", dir);
        d->fe[3] = CreateDirectoryW(f, NULL) ? 0 : GetLastError();
        if (!d->fe[3]) RemoveDirectoryW(f);
        d->fe[4] = DeleteFileW(arg) ? 0 : GetLastError();
        d->callHr = d->code = S_OK;
        d->done = TRUE;
        return;
    }
    if (op == OP_KILL)
    {
        HANDLE ph = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, (DWORD)wcstoul(arg, NULL, 10));

        if (ph)
        {
            TerminateProcess(ph, 0);
            d->found = WaitForSingleObject(ph, 10000) == WAIT_OBJECT_0;
            CloseHandle(ph);
        }
        d->callHr = d->code = S_OK;
        d->done = TRUE;
        return;
    }
    if (op == OP_ALIVE)
    {
        HANDLE ph = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)wcstoul(arg, NULL, 10));

        d->found = ph && WaitForSingleObject(ph, 0) == WAIT_TIMEOUT;
        if (ph) CloseHandle(ph);
        d->callHr = d->code = S_OK;
        d->done = TRUE;
        return;
    }
    if (op == OP_ALIAS || op == OP_ALIAS_START)
    {
        alias_op(op, arg, d);
        return;
    }
    if (op == OP_LOGON)
    {
        DWORD (WINAPI *logon)(void);
        HMODULE client = LoadLibraryW(L"appxdeploymentclient.dll");
        HKEY key;

        logon = client ? (DWORD (WINAPI *)(void))GetProcAddress(client, "AppxLogonSync") : NULL;
        DWORD raw = logon ? logon() : ERROR_PROC_NOT_FOUND;

        d->extended = raw;     /* the raw value: a Win32 error of the service or the user part, or an HRESULT of the shell */
        d->callHr = d->code = raw ? ((raw & 0x80000000) ? (HRESULT)raw : HRESULT_FROM_WIN32(raw)) : S_OK;
        d->found = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\orm5probe", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS;
        if (d->found) RegCloseKey(key);
        d->done = TRUE;
        return;
    }
    if (op == OP_START)
    {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        WCHAR cmd[MAX_PATH * 2];
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
        ExpandEnvironmentStringsW(arg, cmd, MAX_PATH * 2);
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        {
            d->pid = pi.dwProcessId; d->callHr = S_OK; d->code = S_OK;
            /* a program that is gone within a moment says so: status 99 and its exit code in extended */
            if (WaitForSingleObject(pi.hProcess, 1500) == WAIT_OBJECT_0)
            {
                DWORD ec = 0;
                GetExitCodeProcess(pi.hProcess, &ec);
                d->status = 99; d->extended = (HRESULT)ec;
            }
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        else d->callHr = d->code = HRESULT_FROM_WIN32(GetLastError());
        d->done = TRUE;
        return;
    }
    if (!pm) { d->callHr = d->code = E_NOINTERFACE; d->done = TRUE; return; }
    ph.vtbl = ph_vtbl; ph.d = d;
    switch (op)
    {
    case OP_ADD:
    case OP_STAGE:
        uri = make_uri(arg);
        dbg("op %d path %ls uri %p\n", (int)op, arg, uri);
        if (!uri) { hr = E_FAIL; break; }
        if (op == OP_ADD) hr = M(pm, 6, FN_ADD)(pm, uri, NULL, opts, &async);
        else hr = M(pm, 9, FN_STAGE)(pm, uri, NULL, &async);
        dbg("call hr 0x%08lx async %p\n", (ULONG)hr, async);
        break;
    case OP_REMOVE:
        str = hs(arg);
        hr = M(pm, 8, FN_STR_OUT)(pm, str, &async);
        break;
    case OP_REMOVE_ALL:
        str = hs(arg);
        if (SUCCEEDED(hr = M(pm, 0, FN_QI)(pm, &IID_IPM2, (void **)&pm2)))
            hr = M(pm2, 6, FN_REMOVE_OPT)(pm2, str, opts, &async);
        break;
    case OP_PROVISION:
    case OP_DEPROVISION:
        str = hs(arg);
        if (SUCCEEDED(hr = M(pm, 0, FN_QI)(pm, op == OP_PROVISION ? &IID_IPM6 : &IID_IPM8, (void **)&pmx)))
            hr = M(pmx, 6, FN_STR_OUT)(pmx, str, &async);
        break;
    case OP_FIND:
    {
        WCHAR sid[200];
        PVOID hsid, hfam = hs(arg);
        IObj *list = NULL, *it = NULL;
        BOOLEAN has = FALSE;
        own_sid(sid, 200);
        hsid = hs(sid);
        hr = M(pm, 20, FN_FIND_SID_FAMILY)(pm, hsid, hfam, &list);
        pWindowsDeleteString(hsid); pWindowsDeleteString(hfam);
        d->callHr = d->code = hr;
        if (SUCCEEDED(hr) && list)
        {
            if (SUCCEEDED(M(list, 6, FN_RESULTS)(list, &it)) && it)
            {
                M(it, 7, FN_BOOLEAN)(it, &has);
                M(it, 2, FN_REL)(it);
            }
            M(list, 2, FN_REL)(list);
        }
        d->found = has;
        d->done = TRUE;
        return;
    }
    case OP_FIND_FULL:
    {
        PVOID hfull = hs(arg);
        IObj *package = NULL;

        hr = M(pm, 17, FN_STR_OUT)(pm, hfull, &package);
        pWindowsDeleteString(hfull);
        d->callHr = d->code = hr;
        d->found = SUCCEEDED(hr) && package != NULL;
        if (package) M(package, 2, FN_REL)(package);
        d->done = TRUE;
        return;
    }
    case OP_FIND_FAMILY:
    case OP_FIND_NAME:
    {
        WCHAR first[MAX_PATH], *bar;
        PVOID h1, h2 = NULL;
        IObj *list = NULL, *it = NULL;
        BOOLEAN has = FALSE;

        lstrcpynW(first, arg, MAX_PATH);
        bar = wcschr(first, L'|');
        if (bar) *bar = 0;
        h1 = hs(first);
        if (op == OP_FIND_FAMILY) hr = M(pm, 19, FN_STR_OUT)(pm, h1, &list);
        else
        {
            h2 = hs(bar ? bar + 1 : L"");
            hr = M(pm, 13, FN_FIND_SID_FAMILY)(pm, h1, h2, &list);
            pWindowsDeleteString(h2);
        }
        pWindowsDeleteString(h1);
        d->callHr = d->code = hr;
        if (SUCCEEDED(hr) && list)
        {
            if (SUCCEEDED(M(list, 6, FN_RESULTS)(list, &it)) && it)
            {
                M(it, 7, FN_BOOLEAN)(it, &has);
                M(it, 2, FN_REL)(it);
            }
            M(list, 2, FN_REL)(list);
        }
        d->found = has;
        d->done = TRUE;
        return;
    }
    default:
        break;
    }
    d->callHr = hr;
    d->code = hr;
    if (str) pWindowsDeleteString(str);
    if (uri) M(uri, 2, FN_REL)(uri);
    if (pm2) M(pm2, 2, FN_REL)(pm2);
    if (pmx) M(pmx, 2, FN_REL)(pmx);
    if (FAILED(hr) || !async) { d->done = TRUE; d->elapsed = GetTickCount() - t0; return; }

    M(async, 6, FN_PUT)(async, &ph);   /* put_Progress */
    if (SUCCEEDED(M(async, 0, FN_QI)(async, &IID_IAsyncInfo_, (void **)&info)) && info)
    {
        int st = 0;
        DWORD limit = GetTickCount();
        for (;;)
        {
            if (FAILED(M(info, 7, FN_INT)(info, &st))) break;
            if (st != 0) break;
            if (cancelMs && !cancelled && GetTickCount() - t0 >= cancelMs)
            {
                int after = -1;
                cancelled = 1;
                M(info, 9, FN_VOID)(info);
                M(info, 7, FN_INT)(info, &after);
                d->statusAfterCancel = after;
            }
            if (GetTickCount() - limit > 300000) break;
            Sleep(5);
        }
        d->status = st;
        M(info, 8, FN_HR)(info, &d->errorCode);
    }
    if (SUCCEEDED(M(async, 10, FN_RESULTS)(async, &res)) && res)
    {
        PVOID text = NULL;
        GUID id;
        d->haveResult = TRUE;
        M(res, 8, FN_HR)(res, &d->extended);
        if (SUCCEEDED(M(res, 6, FN_HSTR)(res, &text)))
        {
            UINT32 len = 0;
            if (text) pWindowsGetStringRawBuffer(text, &len);
            d->textEmpty = !text || !len;
            if (text) pWindowsDeleteString(text);
        }
        memset(&id, 0, sizeof(id));
        if (SUCCEEDED(M(res, 7, FN_GUID)(res, &id))) d->activityId = !IsEqualGUID(&id, &GUID_NULL);
        M(res, 2, FN_REL)(res);
    }
    if (d->status == 3) d->code = d->errorCode ? d->errorCode : d->extended;
    else if (d->status == 2) d->code = d->extended;
    else if (d->status == 1) d->code = FAILED(d->extended) ? d->extended : S_OK;
    else d->code = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    M(async, 2, FN_REL)(async);
    if (info) M(info, 2, FN_REL)(info);
    d->done = TRUE;
    d->elapsed = GetTickCount() - t0;
}

/* ---------------------------------------------------------------------------------------------- worker */

static void who_path(const WCHAR *user, const WCHAR *what, WCHAR *out)
{
    _snwprintf(out, MAX_PATH, L"%ls\\%ls_%ls.bin", g_work, what, user);
}

typedef struct { DWORD op, opts, cancelMs; WCHAR arg[MAX_PATH]; } JOB;

void AppxWorkerMain(void)
{
    WCHAR user[64], jp[MAX_PATH], rp[MAX_PATH], win[MAX_PATH];
    DWORD n = 64, got;
    JOB job;
    DEPLOY d;
    HANDLE h;

    if (!GetUserNameW(user, &n)) return;
    GetWindowsDirectoryW(win, MAX_PATH);
    _snwprintf(g_work, MAX_PATH, L"%ls\\Temp\\AppxApitest", win);
    who_path(user, L"job", jp);
    who_path(user, L"res", rp);
    h = CreateFileW(jp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { skip("AppxWorker is started by the other tests\n"); return; }
    if (!ReadFile(h, &job, sizeof(job), &got, NULL) || got != sizeof(job)) { CloseHandle(h); return; }
    CloseHandle(h);
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) { /* already initialised is fine */ }
    {
        HMODULE combase = LoadLibraryW(L"combase.dll");
        if (!combase) return;
        pRoGetActivationFactory = (FN_ROGAF)GetProcAddress(combase, "RoGetActivationFactory");
        pWindowsCreateString = (FN_WCS)GetProcAddress(combase, "WindowsCreateString");
        pWindowsDeleteString = (FN_WDS)GetProcAddress(combase, "WindowsDeleteString");
        pWindowsGetStringRawBuffer = (FN_WGRB)GetProcAddress(combase, "WindowsGetStringRawBuffer");
        if (!pRoGetActivationFactory || !pWindowsCreateString || !pWindowsDeleteString || !pWindowsGetStringRawBuffer) return;
    }
    local_op((DEPLOY_OP)job.op, job.arg, job.opts, job.cancelMs, &d);
    h = CreateFileW(rp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, &d, sizeof(d), &got, NULL); CloseHandle(h); }
}

static void std_op(CALLER who, DEPLOY_OP op, const WCHAR *arg, DWORD opts, DWORD cancelMs, DEPLOY *out)
{
    JOB job;
    WCHAR jp[MAX_PATH], rp[MAX_PATH], me[MAX_PATH], cmd[MAX_PATH + 40];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE h;
    DWORD got;

    memset(out, 0, sizeof(*out));
    out->callHr = out->code = E_FAIL;
    out->statusAfterCancel = -1;
    if (!g_haveUsers) return;
    memset(&job, 0, sizeof(job));
    job.op = op; job.opts = opts; job.cancelMs = cancelMs;
    lstrcpynW(job.arg, arg ? arg : L"", MAX_PATH);
    who_path(g_user[who], L"job", jp);
    who_path(g_user[who], L"res", rp);
    DeleteFileW(rp);
    h = CreateFileW(jp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, &job, sizeof(job), &got, NULL);
    CloseHandle(h);
    GetModuleFileNameW(NULL, me, MAX_PATH);
    _snwprintf(cmd, MAX_PATH + 40, L"\"%ls\" AppxWorker", me);
    memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    if (!CreateProcessWithLogonW(g_user[who], L".", g_pw[who], LOGON_WITH_PROFILE, NULL, cmd, CREATE_NO_WINDOW, NULL, g_work, &si, &pi))
    {
        out->callHr = out->code = HRESULT_FROM_WIN32(GetLastError());
        return;
    }
    WaitForSingleObject(pi.hProcess, 400000);
    {
        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        h = CreateFileW(rp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            DEPLOY d;
            if (ReadFile(h, &d, sizeof(d), &got, NULL) && got == sizeof(d)) *out = d;
            CloseHandle(h);
        }
        else trace("the worker of %ls left no result: exit code 0x%08lx, open error %lu\n", g_user[who], exitCode, GetLastError());
    }
}

void AppxDeploy(CALLER who, DEPLOY_OP op, const WCHAR *arg, DWORD opts, DWORD cancelMs, DEPLOY *out)
{
    if (who == CALLER_ADMIN) local_op(op, arg, opts, cancelMs, out);
    else std_op(who, op, arg, opts, cancelMs, out);
    if (op == OP_START && out->pid && g_npids < 16) g_pids[g_npids++] = out->pid;
}

BOOL AppxRegistered(CALLER who, const WCHAR *family)
{
    DEPLOY d;
    AppxDeploy(who, OP_FIND, family, 0, 0, &d);
    return SUCCEEDED(d.code) && d.found;
}

void AppxPurge(const WCHAR *fullName, const WCHAR *family)
{
    DEPLOY d;
    if (fullName && *fullName) local_op(OP_REMOVE_ALL, fullName, 0x80000, 0, &d);
    if (family && *family) local_op(OP_DEPROVISION, family, 0, 0, &d);
}

void AppxFolderPath(const WCHAR *fullName, WCHAR *out)
{
    WCHAR pf[MAX_PATH];
    /* The package root is the machine's own Program Files: a 32-bit caller has "Program Files (x86)" in %ProgramFiles% and
     * the machine's directory in %ProgramW6432% */
    if (!GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) && !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
        lstrcpyW(pf, L"C:\\Program Files");
    _snwprintf(out, MAX_PATH, L"%ls\\WindowsApps\\%ls", pf, fullName);
}

BOOL AppxFolderExists(const WCHAR *fullName)
{
    WCHAR p[MAX_PATH];
    AppxFolderPath(fullName, p);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

void AppxKillPid(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (h) { TerminateProcess(h, 0); CloseHandle(h); }
    else if (g_haveUsers)
    {
        /* a process of a standard user is not open to the administrator here: its owner ends it (the program that started it is one of the two) */
        WCHAR arg[16];
        DEPLOY d;
        int who;

        _snwprintf(arg, 16, L"%lu", pid);
        for (who = CALLER_STD; who <= CALLER_STD2; who++)
        {
            std_op((CALLER)who, OP_KILL, arg, 0, 0, &d);
            if (d.done && d.found) break;
        }
    }
}
